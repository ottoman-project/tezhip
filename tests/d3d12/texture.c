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

static ID3D12Resource *resource(ID3D12Device *d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state,
                                const D3D12_RESOURCE_DESC *desc) {
    D3D12_HEAP_PROPERTIES h = {.Type = type, .CreationNodeMask = 1, .VisibleNodeMask = 1};
    ID3D12Resource *r = NULL;
    if (FAILED(ID3D12Device_CreateCommittedResource(d, &h, 0, desc, state, NULL, &IID_ID3D12Resource,
                                                    (void **)&r)))
        return NULL;
    return r;
}
static void transition(ID3D12GraphicsCommandList *l, ID3D12Resource *r, UINT subresource) {
    D3D12_RESOURCE_BARRIER b = {
        .Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
        .Transition = {r, subresource, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}

static int reject_self_copy(ID3D12Device *d, ID3D12CommandAllocator *allocator, ID3D12Resource *r) {
    ID3D12GraphicsCommandList *list = NULL;
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL,
                                         &IID_ID3D12GraphicsCommandList, (void **)&list) == S_OK);
    ID3D12GraphicsCommandList_CopyResource(list, r, r);
    EXPECT(ID3D12GraphicsCommandList_Close(list) == E_INVALIDARG);
    ID3D12GraphicsCommandList_Release(list);
    EXPECT(ID3D12CommandAllocator_Reset(allocator) == S_OK);
    return 0;
}

// A depth-stencil texture with two layers and two mips. Subresources 3 and 7
// address the same 4 x 2 rectangle on the depth and stencil planes respectively.
static int planes(ID3D12Device *d, ID3D12CommandQueue *q, ID3D12Fence *f) {
    D3D12_RESOURCE_DESC image = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 8, .Height = 4,
        .DepthOrArraySize = 2, .MipLevels = 2, .Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT,
        .SampleDesc = {1, 0}, .Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout[2];
    UINT64 row[2];
    for (int p = 0; p < 2; ++p) {
        ID3D12Device_GetCopyableFootprints(d, &image, 3 + 4 * p, 1, p * 1024, &layout[p], NULL, &row[p], NULL);
        EXPECT(row[p] == (p ? 4 : 16) && layout[p].Footprint.RowPitch == 512);
    }
    D3D12_RESOURCE_DESC buffer = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 4096,
        .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *up = resource(d, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, &buffer);
    ID3D12Resource *down = resource(d, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, &buffer);
    ID3D12Resource *a = resource(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, &image);
    ID3D12Resource *b = resource(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, &image);
    EXPECT(up && down && a && b);
    uint8_t *bytes;
    EXPECT(ID3D12Resource_Map(up, 0, NULL, (void **)&bytes) == S_OK);
    memset(bytes, 0, 4096);
    for (int i = 0; i < 8; ++i) {
        ((float *)(bytes + 512 * (i / 4)))[i % 4] = (i + 1) / 16.0f;
        bytes[1024 + 512 * (i / 4) + i % 4] = (uint8_t)(70 + i);
    }
    ID3D12Resource_Unmap(up, 0, NULL);
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList *list;
    EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocator) == S_OK);
    EXPECT(!reject_self_copy(d, allocator, a));
    EXPECT(!reject_self_copy(d, allocator, up));
    EXPECT(!reject_self_copy(d, allocator, NULL));
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL,
                                         &IID_ID3D12GraphicsCommandList, (void **)&list) == S_OK);
    D3D12_TEXTURE_COPY_LOCATION src = {.pResource = up, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    D3D12_TEXTURE_COPY_LOCATION dst = {.pResource = down, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    D3D12_TEXTURE_COPY_LOCATION first = {.pResource = a}, second = {.pResource = b};
    // A has varying depth and stencil, B has zero depth. Copy only A's stencil into B.
    for (int p = 0; p < 2; ++p) {
        first.SubresourceIndex = 3 + 4 * p;
        src.PlacedFootprint = layout[p];
        ID3D12GraphicsCommandList_CopyTextureRegion(list, &first, 0, 0, 0, &src, NULL);
    }
    src.PlacedFootprint = layout[0];
    src.PlacedFootprint.Offset = 2048;
    second.SubresourceIndex = 3;
    ID3D12GraphicsCommandList_CopyTextureRegion(list, &second, 0, 0, 0, &src, NULL);
    transition(list, a, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES);
    second.SubresourceIndex = first.SubresourceIndex = 7;
    ID3D12GraphicsCommandList_CopyTextureRegion(list, &second, 0, 0, 0, &first, NULL);
    transition(list, b, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES);
    for (int p = 0; p < 2; ++p) {
        second.SubresourceIndex = first.SubresourceIndex = 3 + 4 * p;
        dst.PlacedFootprint = layout[p];
        ID3D12GraphicsCommandList_CopyTextureRegion(list, &dst, 0, 0, 0, &first, NULL);
        dst.PlacedFootprint.Offset += 2048;
        ID3D12GraphicsCommandList_CopyTextureRegion(list, &dst, 0, 0, 0, &second, NULL);
    }
    EXPECT(ID3D12GraphicsCommandList_Close(list) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)list};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 2) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 2, NULL) == S_OK);
    EXPECT(ID3D12Resource_Map(down, 0, NULL, (void **)&bytes) == S_OK);
    for (int i = 0; i < 8; ++i) {
        int y = 512 * (i / 4), x = i % 4;
        float za = ((float *)(bytes + y))[x], zb = ((float *)(bytes + 2048 + y))[x];
        int sa = bytes[1024 + y + x], sb = bytes[3072 + y + x];
        if (za != (i + 1) / 16.0f || zb != 0.0f || sa != 70 + i || sb != 70 + i) {
            fprintf(stderr, "texel %d depth %g %g stencil %d %d\n", i, za, zb, sa, sb);
            return 1;
        }
    }
    ID3D12Resource_Unmap(down, 0, NULL);
    // The first index past both planes is still invalid.
    EXPECT(ID3D12CommandAllocator_Reset(allocator) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(list, allocator, NULL) == S_OK);
    first.SubresourceIndex = 8;
    ID3D12GraphicsCommandList_CopyTextureRegion(list, &dst, 0, 0, 0, &first, NULL);
    EXPECT(ID3D12GraphicsCommandList_Close(list) == E_INVALIDARG);
    ID3D12GraphicsCommandList_Release(list);
    ID3D12CommandAllocator_Release(allocator);
    ID3D12Resource_Release(a);
    ID3D12Resource_Release(b);
    ID3D12Resource_Release(up);
    ID3D12Resource_Release(down);
    return 0;
}
int main(void) {
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_RESOURCE_DESC image = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D,
                                 .Width = 9,
                                 .Height = 6,
                                 .DepthOrArraySize = 2,
                                 .MipLevels = 1,
                                 .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {1, 0}};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout;
    UINT rows;
    UINT64 rowBytes, bytes;
    ID3D12Device_GetCopyableFootprints(d, &image, 0, 1, 512, &layout, &rows, &rowBytes, &bytes);
    EXPECT(rows == 6 && rowBytes == 36 && bytes == 5 * 256 + 36 && layout.Footprint.RowPitch == 256 &&
           layout.Offset == 512);
    D3D12_RESOURCE_DESC buffer = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER,
                                  .Width = 512 + bytes,
                                  .Height = 1,
                                  .MipLevels = 1,
                                  .DepthOrArraySize = 1,
                                  .SampleDesc = {1, 0},
                                  .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *src = resource(d, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, &buffer);
    ID3D12Resource *dst = resource(d, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, &buffer);
    ID3D12Resource *one = resource(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, &image);
    ID3D12Resource *two = resource(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, &image);
    EXPECT(src && dst && one && two);
    uint8_t *data;
    EXPECT(ID3D12Resource_Map(src, 0, NULL, (void **)&data) == S_OK);
    for (unsigned y = 0; y < 6; ++y)
        for (unsigned x = 0; x < 36; ++x)
            data[512 + y * 256 + x] = (uint8_t)(y * 37 + x);
    ID3D12Resource_Unmap(src, 0, NULL);
    EXPECT(ID3D12Resource_Map(dst, 0, NULL, (void **)&data) == S_OK);
    memset(data, 0xa5, buffer.Width);
    ID3D12Resource_Unmap(dst, 0, NULL);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q;
    ID3D12CommandAllocator *a;
    ID3D12GraphicsCommandList *l;
    ID3D12Fence *f;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(!reject_self_copy(d, a, one));
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList,
                                          (void **)&l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, 0, &IID_ID3D12Fence, (void **)&f) == S_OK);
    D3D12_TEXTURE_COPY_LOCATION up = {
        .pResource = src, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = layout};
    D3D12_TEXTURE_COPY_LOCATION down = up;
    down.pResource = dst;
    D3D12_TEXTURE_COPY_LOCATION t1 = {.pResource = one}, next = {.pResource = one, .SubresourceIndex = 1};
    D3D12_TEXTURE_COPY_LOCATION t2 = {.pResource = two, .SubresourceIndex = 1};
    D3D12_BOX box = {1, 2, 0, 6, 5, 1};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &t1, 2, 1, 0, &up, &box);
    // Only layer 0 is a copy source. Layer 1 is still a destination on the same texture.
    transition(l, one, 0);
    box = (D3D12_BOX){2, 1, 0, 7, 4, 1};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &next, 0, 0, 0, &t1, &box);
    transition(l, one, 1);
    ID3D12GraphicsCommandList_CopyResource(l, two, one);
    transition(l, two, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES);
    box = (D3D12_BOX){0, 0, 0, 5, 3, 1};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &down, 3, 2, 0, &t2, &box);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    // Identical subresources remain invalid, even when the rectangles are disjoint.
    EXPECT(ID3D12GraphicsCommandList_Reset(l, a, NULL) == S_OK);
    box = (D3D12_BOX){0, 0, 0, 1, 1, 1};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &next, 1, 0, 0, &next, &box);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == E_INVALIDARG);
    ID3D12Resource_Release(src);
    ID3D12Resource_Release(one);
    ID3D12Resource_Release(two);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    EXPECT(ID3D12Resource_Map(dst, 0, NULL, (void **)&data) == S_OK);
    for (size_t i = 0; i < buffer.Width; ++i) {
        size_t y = i < 512 ? 6 : (i - 512) / 256, x = i < 512 ? 0 : (i - 512) % 256;
        unsigned expected = (y >= 2 && y < 5 && x >= 12 && x < 32) ? (unsigned)(y * 37 + x - 8) : 0xa5;
        EXPECT(data[i] == expected);
    }
    ID3D12Resource_Unmap(dst, 0, NULL);
    ID3D12Resource_Release(dst);
    EXPECT(planes(d, q, f) == 0);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == S_OK && ID3D12Device_Release(d) == 0);
    return 0;
}
