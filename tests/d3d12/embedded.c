// Root signatures in shaders: a compute pipeline made without a root signature takes
// the one embedded.cs holds (a table of u0); one whose shader holds none is refused. A root
// signature made from the whole shader container is compatible with it: set on the list, the
// dispatch stores 0x1234 through the table.
// Arguments: embedded.cs.dxbc (tests/d3d12/embedded_cs.py), count.cs.dxbc (no root signature).
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

static void *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *data = malloc(*size);
    if (data && fread(data, 1, *size, f) != *size) { free(data); data = NULL; }
    fclose(f);
    return data;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    size_t cs_size = 0, bare_size = 0;
    void *cs = read_file(argv[1], &cs_size), *bare = read_file(argv[2], &bare_size);
    EXPECT(cs && bare);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);

    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.CS = {cs, cs_size}};
    ID3D12PipelineState *pipeline = NULL, *refused = NULL;
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    pd.CS = (D3D12_SHADER_BYTECODE){bare, bare_size};
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&refused) == E_INVALIDARG && !refused);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, cs, cs_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 256, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
    ID3D12Resource *stored = NULL, *readback = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, NULL,
                                                &IID_ID3D12Resource, (void **)&stored) == S_OK);
    bd.Flags = D3D12_RESOURCE_FLAG_NONE;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&readback) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 1,
                                     .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *heap = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap) == S_OK);
    D3D12_UNORDERED_ACCESS_VIEW_DESC raw_view = {.Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                                 .Buffer = {0, 64, 0, 0, D3D12_BUFFER_UAV_FLAG_RAW}};
    ID3D12Device_CreateUnorderedAccessView(d, stored, NULL, &raw_view, ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap));

    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &heap);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 0, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(heap));
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                      .Transition = {stored, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, stored, 0, 256);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    uint32_t *words = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&words) == S_OK);
    printf("stored %#x\n", words[0]);
    EXPECT(words[0] == 0x1234);
    ID3D12Resource_Unmap(readback, 0, NULL);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12DescriptorHeap_Release(heap);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(stored);
    ID3D12RootSignature_Release(root);
    ID3D12PipelineState_Release(pipeline);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(cs);
    free(bare);
    return 0;
}
