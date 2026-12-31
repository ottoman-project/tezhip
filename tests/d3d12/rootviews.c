// Root descriptors: a compute stage reads a root CBV and a root SRV and writes a
// root UAV, each a buffer's GPU address in the root block, read as physical
// pointers. It runs twice, the CBV's address moved to other parameters between, and both results
// are checked. A dispatch with a root descriptor its shader reads unset dispatches nothing; one it does not read may be.
// Argument: the compute stage's DXBC (rootviews.cs.dxbc).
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

enum { N = 16 };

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

// A DXBC container holding one version 1.0 RTS0 part: a root CBV at b0, a root SRV at t0 and a
// root UAV at u0, each visible to every stage; with `unread`, after a root CBV at b1. (Tezhip reads no checksum.)
static size_t root_signature(uint8_t *out, int unread) {
    uint8_t part[104];
    const uint32_t count = unread ? 4 : 3, size = 24 + 20 * count;
    memset(part, 0, sizeof part);
    put(part + 0, 1);
    put(part + 4, count);
    put(part + 8, 24);      // at 24
    put(part + 12, 0);      // no static samplers
    put(part + 16, size);
    put(part + 20, 0);
    const uint32_t kinds[4] = {D3D12_ROOT_PARAMETER_TYPE_CBV, D3D12_ROOT_PARAMETER_TYPE_CBV, D3D12_ROOT_PARAMETER_TYPE_SRV, D3D12_ROOT_PARAMETER_TYPE_UAV};
    for (uint32_t k = 0; k < count; ++k) {
        const uint32_t views = 24 + 12 * count;     // their registers and spaces
        put(part + 24 + 12 * k, kinds[unread ? k : k + 1]);
        put(part + 28 + 12 * k, D3D12_SHADER_VISIBILITY_ALL);
        put(part + 32 + 12 * k, views + 8 * k);
        put(part + views + 8 * k, unread && k == 0);
        put(part + views + 4 + 8 * k, 0);
    }
    size_t total = 32 + 4 + 8 + size;
    memcpy(out, "DXBC", 4);
    memset(out + 4, 0, 16);
    put(out + 20, 1);
    put(out + 24, (uint32_t)total);
    put(out + 28, 1);
    put(out + 32, 36);
    memcpy(out + 36, "RTS0", 4);
    put(out + 40, size);
    memcpy(out + 44, part, size);
    return total;
}

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 size, D3D12_RESOURCE_FLAGS flags,
                              D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = size, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = flags};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static void transition(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}

static int execute(ID3D12CommandQueue *q, ID3D12GraphicsCommandList *l, ID3D12Fence *f, UINT64 value) {
    if (ID3D12GraphicsCommandList_Close(l) != S_OK) return 0;
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    return ID3D12CommandQueue_Signal(q, f, value) == S_OK && ID3D12Fence_SetEventOnCompletion(f, value, NULL) == S_OK;
}

static int check(ID3D12Resource *readback, const uint32_t *input, uint32_t scale, uint32_t bias) {
    uint32_t *words = NULL;
    if (ID3D12Resource_Map(readback, 0, NULL, (void **)&words) != S_OK) return 0;
    int ok = 1;
    for (unsigned i = 0; i < N; ++i)
        if (words[i] != input[i] * scale + bias) {
            fprintf(stderr, "word %u: %u, expected %u\n", i, words[i], input[i] * scale + bias);
            ok = 0;
        }
    ID3D12Resource_Unmap(readback, 0, NULL);
    return ok;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    size_t cs_size = 0;
    void *cs = read_file(argv[1], &cs_size);
    EXPECT(cs);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);

    uint8_t blob[160];
    size_t blob_size = root_signature(blob, 0);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {cs, cs_size}};
    ID3D12PipelineState *pipeline = NULL;
    HRESULT hr = ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline);
    EXPECT(hr == S_OK);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    // One upload buffer: the input words at 0, parameters (3, 5) at 256 and (2, 7) at 512.
    uint32_t input[N];
    for (unsigned i = 0; i < N; ++i) input[i] = 7 * i + 1;
    ID3D12Resource *upload = buffer(d, D3D12_HEAP_TYPE_UPLOAD, 1024, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *output = buffer(d, D3D12_HEAP_TYPE_DEFAULT, 4 * N, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, 4 * N, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(upload && output && readback);
    uint8_t *mapped = NULL;
    EXPECT(ID3D12Resource_Map(upload, 0, NULL, (void **)&mapped) == S_OK);
    memcpy(mapped, input, sizeof input);
    const uint32_t first[2] = {3, 5}, second[2] = {2, 7};
    memcpy(mapped + 256, first, sizeof first);
    memcpy(mapped + 512, second, sizeof second);
    ID3D12Resource_Unmap(upload, 0, NULL);
    D3D12_GPU_VIRTUAL_ADDRESS base = ID3D12Resource_GetGPUVirtualAddress(upload);
    D3D12_GPU_VIRTUAL_ADDRESS target_address = ID3D12Resource_GetGPUVirtualAddress(output);
    EXPECT(base && target_address && base != target_address);
    EXPECT(ID3D12Resource_GetGPUVirtualAddress(upload) == base);

    ID3D12GraphicsCommandList *l = NULL;
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(l, 0, base + 256);
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(l, 1, base);
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 2, target_address);
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    transition(l, output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, output, 0, 4 * N);
    EXPECT(execute(q, l, f, 1));
    EXPECT(check(readback, input, 3, 5));

    // The CBV alone moved: the SRV and UAV words stay set.
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(l, a, pipeline) == S_OK);
    transition(l, output, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(l, 0, base + 256);
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(l, 1, base);
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 2, target_address);
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(l, 0, base + 512);
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    transition(l, output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, output, 0, 4 * N);
    EXPECT(execute(q, l, f, 2));
    EXPECT(check(readback, input, 2, 7));

    // A dispatch with its root UAV unset (whose address would be read) dispatches nothing: the
    // words stay those of the second run.
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(l, a, pipeline) == S_OK);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(l, 0, base + 256);
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(l, 1, base);
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    transition(l, output, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    transition(l, output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, output, 0, 4 * N);
    EXPECT(execute(q, l, f, 3));
    EXPECT(check(readback, input, 2, 7));

    // A root parameter no shader reads (b1, before those it reads) may stay unset (MiniEngine's root
    // signature leaves its own so): the dispatch goes ahead.
    ID3D12RootSignature *wider = NULL;
    ID3D12PipelineState *spare = NULL;
    blob_size = root_signature(blob, 1);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&wider) == S_OK);
    pd.pRootSignature = wider;
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&spare) == S_OK);
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(l, a, spare) == S_OK);
    transition(l, output, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, wider);
    ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(l, 1, base + 256);
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(l, 2, base);
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 3, target_address);
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    transition(l, output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, output, 0, 4 * N);
    EXPECT(execute(q, l, f, 4));
    EXPECT(check(readback, input, 3, 5));
    ID3D12PipelineState_Release(spare);
    ID3D12RootSignature_Release(wider);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(output);
    ID3D12Resource_Release(upload);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(cs);
    printf("root descriptors read by address\n");
    return 0;
}
