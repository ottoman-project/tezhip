// UAV counters: structured UAVs u0 and u1 with counters 4096 bytes apart in one
// buffer, starting at 5 and 10. counters.cs's 8 threads each append id + 100 to u0 at the index its
// counter gives, and the first 3 store their ids in u1 at indices its counter takes away. After:
// counter 0 is 13 with u0[5..12] holding 100..107 in some order, counter 1 is 7 with u1[7..9]
// holding 0..2.
// MoltenVK loses the second UAV's writes, so counters are refused over it (DXGI_ERROR_UNSUPPORTED).
// Arguments: counters.cs.dxbc (tests/d3d12/counters_cs.py).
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

enum { WORDS = 16, COUNTERS = 8192 };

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

static void put(uint8_t *at, uint32_t value) { memcpy(at, &value, 4); }

// A version 1.0 root signature of one table: UAVs u0 and u1.
static size_t root_signature(uint8_t *out) {
    uint32_t part = 24 + 12 + 8 + 20;
    memset(out, 0, 44 + part);
    memcpy(out, "DXBC", 4);
    put(out + 20, 1);
    put(out + 24, 44 + part);
    put(out + 28, 1);
    put(out + 32, 36);
    memcpy(out + 36, "RTS0", 4);
    put(out + 40, part);
    uint8_t *p = out + 44;
    put(p, 1);
    put(p + 4, 1);
    put(p + 8, 24);
    put(p + 16, part);
    put(p + 24, D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE);
    put(p + 28, D3D12_SHADER_VISIBILITY_ALL);
    put(p + 32, 36);
    put(p + 36, 1);
    put(p + 40, 44);
    put(p + 44, D3D12_DESCRIPTOR_RANGE_TYPE_UAV);
    put(p + 48, 2);
    return 44 + part;
}

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 width, D3D12_RESOURCE_FLAGS flags,
                              D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = width, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = flags};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static void barrier(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION, .Transition = {r, 0, before, after}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    size_t cs_size = 0;
    void *cs = read_file(argv[1], &cs_size);
    EXPECT(cs);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);

    uint8_t blob[128];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {cs, cs_size}};
    ID3D12PipelineState *pipeline = NULL;
    HRESULT made = ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline);
#ifdef __APPLE__
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    if (target && !strcmp(target, "vulkan")) {
        EXPECT(made == DXGI_ERROR_UNSUPPORTED && !pipeline);
        ID3D12RootSignature_Release(root);
        EXPECT(ID3D12Device_Release(d) == 0);
        free(cs);
        printf("d3d12 counters: refused over MoltenVK\n");
        return 0;
    }
#endif
    EXPECT(made == S_OK);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    const D3D12_RESOURCE_FLAGS uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ID3D12Resource *upload = buffer(d, D3D12_HEAP_TYPE_UPLOAD, COUNTERS + 4 * WORDS, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, COUNTERS + 8 * WORDS, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *counters = buffer(d, D3D12_HEAP_TYPE_DEFAULT, COUNTERS, uav, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *appended = buffer(d, D3D12_HEAP_TYPE_DEFAULT, 4 * WORDS, uav, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *taken = buffer(d, D3D12_HEAP_TYPE_DEFAULT, 4 * WORDS, uav, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(upload && readback && counters && appended && taken);
    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(upload, 0, NULL, (void **)&bytes) == S_OK);
    memset(bytes, 0, COUNTERS + 4 * WORDS);
    put(bytes, 5);
    put(bytes + 4096, 10);
    ID3D12Resource_Unmap(upload, 0, NULL);

    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 2,
                                     .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *heap = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap) == S_OK);
    UINT increment = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    D3D12_UNORDERED_ACCESS_VIEW_DESC view = {.Format = DXGI_FORMAT_UNKNOWN, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                             .Buffer = {.NumElements = WORDS, .StructureByteStride = 4}};
    ID3D12Device_CreateUnorderedAccessView(d, appended, counters, &view, cpu);
    cpu.ptr += increment;
    view.Buffer.CounterOffsetInBytes = 4096;
    ID3D12Device_CreateUnorderedAccessView(d, taken, counters, &view, cpu);

    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, counters, 0, upload, 0, COUNTERS);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, appended, 0, upload, COUNTERS, 4 * WORDS);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, taken, 0, upload, COUNTERS, 4 * WORDS);
    ID3D12Resource *written[] = {counters, appended, taken};
    for (int i = 0; i < 3; ++i) barrier(l, written[i], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &heap);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 0, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(heap));
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    for (int i = 0; i < 3; ++i) barrier(l, written[i], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, counters, 0, COUNTERS);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, COUNTERS, appended, 0, 4 * WORDS);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, COUNTERS + 4 * WORDS, taken, 0, 4 * WORDS);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    uint32_t first = 0, second = 0;
    memcpy(&first, bytes, 4);
    memcpy(&second, bytes + 4096, 4);
    const uint32_t *values = (const uint32_t *)(bytes + COUNTERS), *ids = values + WORDS;
    printf("counters %u %u\n", first, second);
    EXPECT(first == 13 && second == 7);
    unsigned seen = 0, taken_ids = 0;
    for (int i = 0; i < WORDS; ++i) {
        if (i >= 5 && i < 13) {
            EXPECT(values[i] >= 100 && values[i] < 108);
            seen |= 1u << (values[i] - 100);
        } else {
            EXPECT(values[i] == 0);
        }
        if (i >= 7 && i < 10) {
            EXPECT(ids[i] < 3);
            taken_ids |= 1u << ids[i];
        } else {
            EXPECT(ids[i] == 0);
        }
    }
    EXPECT(seen == 0xff && taken_ids == 0x7);
    ID3D12Resource_Unmap(readback, 0, NULL);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12DescriptorHeap_Release(heap);
    ID3D12Resource_Release(taken);
    ID3D12Resource_Release(appended);
    ID3D12Resource_Release(counters);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(upload);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(cs);
    return 0;
}
