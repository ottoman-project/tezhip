#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdio.h>
#include <string.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type, .CreationNodeMask = 1, .VisibleNodeMask = 1};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER,
                                .Width = 128,
                                .Height = 1,
                                .DepthOrArraySize = 1,
                                .MipLevels = 1,
                                .SampleDesc = {1, 0},
                                .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL,
                                             &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}
int main(void) {
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_12_2, &IID_ID3D12Device, (void **)&d) ==
               DXGI_ERROR_UNSUPPORTED &&
           !d);
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &desc, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, desc.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, desc.Type, a, NULL, &IID_ID3D12GraphicsCommandList,
                                          (void **)&l) == S_OK);
    EXPECT(ID3D12CommandAllocator_Reset(a) == E_FAIL);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    ID3D12Resource *src = buffer(d, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *work = buffer(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *dst = buffer(d, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(src && work && dst);
    D3D12_RESOURCE_DESC actual = ID3D12Resource_GetDesc(src);
    EXPECT(actual.Width == 128 && actual.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER);
    EXPECT(!buffer(d, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_GENERIC_READ));
    void *data = NULL;
    EXPECT(ID3D12Resource_Map(work, 0, NULL, &data) == E_INVALIDARG && !data);
    D3D12_RANGE noRead = {0, 0};
    D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                      .Transition = {work, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                                     D3D12_RESOURCE_STATE_COPY_DEST,
                                                     D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    for (unsigned frame = 1; frame <= 3; ++frame) {
        EXPECT(ID3D12Resource_Map(src, 0, &noRead, &data) == S_OK);
        for (unsigned i = 0; i < 128; ++i)
            ((uint8_t *)data)[i] = (uint8_t)(frame * 67 + i);
        ID3D12Resource_Unmap(src, 0, NULL);
        if (frame > 1) {
            EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
            EXPECT(ID3D12GraphicsCommandList_Reset(l, a, NULL) == S_OK);
        }
        ID3D12GraphicsCommandList_CopyResource(l, work, src);
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
        ID3D12GraphicsCommandList_CopyBufferRegion(l, dst, 20, work, 12, 80);
        EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
        ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
        if (frame == 3) {
            EXPECT(ID3D12GraphicsCommandList_Release(l) == 0 && ID3D12CommandAllocator_Release(a) == 0);
            EXPECT(ID3D12Resource_Release(src) == 0 && ID3D12Resource_Release(work) == 0);
        }
        EXPECT(ID3D12CommandQueue_Signal(q, f, frame) == S_OK);
        EXPECT(ID3D12Fence_SetEventOnCompletion(f, frame, NULL) == S_OK &&
               ID3D12Fence_GetCompletedValue(f) == frame);
        EXPECT(ID3D12Resource_Map(dst, 0, NULL, &data) == S_OK);
        for (unsigned i = 0; i < 80; ++i)
            EXPECT(((uint8_t *)data)[20 + i] == (uint8_t)(frame * 67 + 12 + i));
        ID3D12Resource_Unmap(dst, 0, &noRead);
    }
    EXPECT(ID3D12Fence_Signal(f, 12) == S_OK && ID3D12Fence_GetCompletedValue(f) == 12);
    EXPECT(ID3D12CommandQueue_Wait(q, f, 12) == S_OK);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == S_OK);
    ID3D12Device_Release(d);
    EXPECT(ID3D12Resource_Release(dst) == 0 && ID3D12CommandQueue_Release(q) == 0 &&
           ID3D12Fence_Release(f) == 0);
    return 0;
}
