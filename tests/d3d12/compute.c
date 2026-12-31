// Compute pipelines and Dispatch: a compute stage reads root constants, a
// structured buffer SRV and a texture through a static sampler, and writes a raw buffer UAV and a
// typed one, all through one descriptor table. It runs on a compute queue's list, then again on a
// direct list with one root constant changed after a UAV barrier, then through ExecuteIndirect
// (a dispatch signature, an empty command first); each result is copied to a readback buffer and
// checked.
// Argument: the compute stage's DXBC (compute.cs.dxbc).
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <float.h>
#include <math.h>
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

enum { N = 16, SIDE = 4 };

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
static void put_float(uint8_t *at, float value) { memcpy(at, &value, 4); }

// A DXBC container holding one version 1.0 RTS0 part: two root constants at b0; a table of t0-t1
// then u0-u1; a static point-clamp sampler at s0. (Tezhip reads no checksum.)
static size_t root_signature(uint8_t *out) {
    uint8_t part[160];
    memset(part, 0, sizeof part);
    put(part + 0, 1);       // version 1.0
    put(part + 4, 2);       // two parameters
    put(part + 8, 24);      // at 24
    put(part + 12, 1);      // one static sampler
    put(part + 16, 108);    // at 108
    put(part + 20, 0);      // no flags
    // Parameter 0: constants at 48; parameter 1: a table at 60, both visible to every stage.
    put(part + 24, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS);
    put(part + 28, D3D12_SHADER_VISIBILITY_ALL);
    put(part + 32, 48);
    put(part + 36, D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE);
    put(part + 40, D3D12_SHADER_VISIBILITY_ALL);
    put(part + 44, 60);
    put(part + 48, 0);      // b0
    put(part + 52, 0);
    put(part + 56, 2);      // 2 values
    put(part + 60, 2);      // two ranges
    put(part + 64, 68);     // at 68
    // t0-t1 at the table's start, u0-u1 after them.
    const uint32_t ranges[2][5] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 2, 0, 0, 2}};
    memcpy(part + 68, ranges, sizeof ranges);
    // The static sampler: point filtering, clamped, LODs 0 to FLT_MAX, s0 space 0, every stage.
    uint8_t *s = part + 108;
    put(s + 0, D3D12_FILTER_MIN_MAG_MIP_POINT);
    for (int k = 0; k < 3; ++k) put(s + 4 + 4 * k, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
    put_float(s + 16, 0.0f);
    put(s + 20, 1);
    put(s + 24, D3D12_COMPARISON_FUNC_NEVER);
    put(s + 28, D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK);
    put_float(s + 32, 0.0f);
    put_float(s + 36, FLT_MAX);
    put(s + 40, 0);
    put(s + 44, 0);
    put(s + 48, D3D12_SHADER_VISIBILITY_ALL);
    size_t total = 32 + 4 + 8 + sizeof part;
    memcpy(out, "DXBC", 4);
    memset(out + 4, 0, 16);
    put(out + 20, 1);
    put(out + 24, (uint32_t)total);
    put(out + 28, 1);       // one part
    put(out + 32, 36);      // at 36
    memcpy(out + 36, "RTS0", 4);
    put(out + 40, sizeof part);
    memcpy(out + 44, part, sizeof part);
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

// The words written as input[i] * scale + bias, and texel i as the texture's texel i with i in alpha.
static int check(ID3D12Resource *readback, const uint32_t *input, uint32_t scale, uint32_t bias) {
    uint8_t *bytes = NULL;
    if (ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) != S_OK) return 0;
    int ok = 1;
    for (unsigned i = 0; i < N; ++i) {
        uint32_t word;
        memcpy(&word, bytes + 4 * i, 4);
        if (word != input[i] * scale + bias) {
            fprintf(stderr, "word %u: %u, expected %u\n", i, word, input[i] * scale + bias);
            ok = 0;
        }
        float texel[4];
        memcpy(texel, bytes + 4 * N + 16 * i, 16);
        const float expected[4] = {(float)(80 * (i % SIDE)) / 255.0f, (float)(80 * (i / SIDE)) / 255.0f, 1.0f, (float)i};
        for (int c = 0; c < 4; ++c)
            if (fabsf(texel[c] - expected[c]) > 1e-6f) {
                fprintf(stderr, "texel %u: %g %g %g %g\n", i, texel[0], texel[1], texel[2], texel[3]);
                ok = 0;
                break;
            }
    }
    ID3D12Resource_Unmap(readback, 0, NULL);
    return ok;
}

// Cache the point sampler alone on an independent device. On the dispatch device
// a different static sampler will be registered first.
static int cache_point(const void *cs, size_t size, ID3DBlob **saved) {
    ID3D12Device *device = NULL;
    ID3D12RootSignature *root = NULL;
    ID3D12PipelineState *pipeline = NULL;
    uint8_t bytes[256];
    size_t count = root_signature(bytes);
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&device) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(device, 0, bytes, count, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {.pRootSignature = root, .CS = {cs, size}};
    EXPECT(ID3D12Device_CreateComputePipelineState(device, &desc, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    EXPECT(ID3D12PipelineState_GetCachedBlob(pipeline, saved) == S_OK && ID3D10Blob_GetBufferSize(*saved) >= 60);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    EXPECT(ID3D12Device_Release(device) == 0);
    return 0;
}

int main(int argc, char **argv) {
    int reordered = argc == 3 && !strcmp(argv[2], "--reorder");
    int hinted = argc == 3 && !strcmp(argv[2], "--hint");
    int collision = hinted || (argc == 3 && !strcmp(argv[2], "--collision"));
    if (argc != 2 && !reordered && !collision) return 2;
    size_t cs_size = 0;
    void *cs = read_file(argv[1], &cs_size);
    EXPECT(cs);
    ID3DBlob *saved = NULL;
    if (reordered || collision) EXPECT(!cache_point(cs, cs_size, &saved));
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);

    D3D12_COMMAND_QUEUE_DESC direct_desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    D3D12_COMMAND_QUEUE_DESC compute_desc = {.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE};
    ID3D12CommandQueue *direct = NULL, *compute = NULL;
    ID3D12CommandAllocator *direct_allocator = NULL, *compute_allocator = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &direct_desc, &IID_ID3D12CommandQueue, (void **)&direct) == S_OK);
    EXPECT(ID3D12Device_CreateCommandQueue(d, &compute_desc, &IID_ID3D12CommandQueue, (void **)&compute) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator,
                                               (void **)&direct_allocator) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_COMPUTE, &IID_ID3D12CommandAllocator,
                                               (void **)&compute_allocator) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    uint8_t blob[256];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL;
    if (saved) {
        // This linear sampler with bias 0.28125 shares the point sampler's preferred
        // slot on a full 256-slot heap. The unbiased one gets a different slot.
        uint8_t *sampler = blob + 44 + 108;
        put(sampler, D3D12_FILTER_MIN_MAG_MIP_LINEAR);
        if (collision) put_float(sampler + 16, 0.28125f);
        ID3D12RootSignature *other = NULL;
        EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&other) == S_OK);
        ID3D12RootSignature_Release(other);
        root_signature(blob);
    }
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {cs, cs_size}};
    ID3D12PipelineState *pipeline = NULL;
    if (saved) pd.CachedPSO = (D3D12_CACHED_PIPELINE_STATE){ID3D10Blob_GetBufferPointer(saved), ID3D10Blob_GetBufferSize(saved)};
    HRESULT result = ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline);
    if (collision && !hinted && result != S_OK) {
        EXPECT((uint32_t)result == 0x887e0002u && !pipeline); // D3D12_ERROR_DRIVER_VERSION_MISMATCH
        pd.CachedPSO = (D3D12_CACHED_PIPELINE_STATE){0};
        EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    } else EXPECT(result == S_OK);
    if (saved) {
        ID3DBlob *current = NULL;
        EXPECT(ID3D12PipelineState_GetCachedBlob(pipeline, &current) == S_OK && ID3D10Blob_GetBufferSize(current) >= 60);
        uint32_t before, after;
        memcpy(&before, (uint8_t *)ID3D10Blob_GetBufferPointer(saved) + 56, sizeof before);
        memcpy(&after, (uint8_t *)ID3D10Blob_GetBufferPointer(current) + 56, sizeof after);
        printf("static sampler slots %u -> %u\n", before, after);
        EXPECT((before == after) == (result == S_OK));
        ID3D10Blob_Release(current);
        ID3D10Blob_Release(saved);
    }
    // A compute pipeline without a root signature is refused.
    D3D12_COMPUTE_PIPELINE_STATE_DESC rootless = {.CS = {cs, cs_size}};
    ID3D12PipelineState *refused = NULL;
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &rootless, &IID_ID3D12PipelineState, (void **)&refused) == E_INVALIDARG && !refused);

    // The input: a structured buffer of N words in an upload heap, and a 4 x 4 RGBA8 texture.
    uint32_t input[N];
    for (unsigned i = 0; i < N; ++i) input[i] = 7 * i + 1;
    ID3D12Resource *source = buffer(d, D3D12_HEAP_TYPE_UPLOAD, sizeof input, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    EXPECT(source);
    uint8_t *mapped = NULL;
    EXPECT(ID3D12Resource_Map(source, 0, NULL, (void **)&mapped) == S_OK);
    memcpy(mapped, input, sizeof input);
    ID3D12Resource_Unmap(source, 0, NULL);
    D3D12_HEAP_PROPERTIES default_heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIDE, .Height = SIDE, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}};
    ID3D12Resource *texture = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &default_heap, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&texture) == S_OK);
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
    UINT64 texture_bytes = 0;
    ID3D12Device_GetCopyableFootprints(d, &td, 0, 1, 0, &fp, NULL, NULL, &texture_bytes);
    ID3D12Resource *staging = buffer(d, D3D12_HEAP_TYPE_UPLOAD, texture_bytes, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    EXPECT(staging);
    EXPECT(ID3D12Resource_Map(staging, 0, NULL, (void **)&mapped) == S_OK);
    for (unsigned y = 0; y < SIDE; ++y)
        for (unsigned x = 0; x < SIDE; ++x) {
            uint8_t *texel = mapped + fp.Offset + y * fp.Footprint.RowPitch + 4 * x;
            texel[0] = (uint8_t)(80 * x);
            texel[1] = (uint8_t)(80 * y);
            texel[2] = 255;
            texel[3] = 0;
        }
    ID3D12Resource_Unmap(staging, 0, NULL);

    // The outputs: N words, and N RGBA32F texels.
    ID3D12Resource *words = buffer(d, D3D12_HEAP_TYPE_DEFAULT, 4 * N, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource *texels = buffer(d, D3D12_HEAP_TYPE_DEFAULT, 16 * N, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, 20 * N, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(words && texels && readback);

    // The table: t0 the structured buffer, t1 the texture, u0 the raw words, u1 the typed texels.
    // On million-view hosts place this mixed table at the very end of the heap. Exercise
    // both descriptor writes and shader indexing beyond the old 524,288-view limit.
    const UINT views = getenv("TEZHIP_EXPECT_MILLION_VIEWS") ? 1000000 : 4;
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = views,
                                     .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *heap = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap) == S_OK);
    UINT increment = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    cpu.ptr += (views - 4) * increment;
    D3D12_SHADER_RESOURCE_VIEW_DESC structured = {.Format = DXGI_FORMAT_UNKNOWN, .ViewDimension = D3D12_SRV_DIMENSION_BUFFER,
                                                  .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
                                                  .Buffer = {0, N, 4, D3D12_BUFFER_SRV_FLAG_NONE}};
    ID3D12Device_CreateShaderResourceView(d, source, &structured, cpu);
    cpu.ptr += increment;
    ID3D12Device_CreateShaderResourceView(d, texture, NULL, cpu);
    cpu.ptr += increment;
    D3D12_UNORDERED_ACCESS_VIEW_DESC raw = {.Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                            .Buffer = {0, N, 0, 0, D3D12_BUFFER_UAV_FLAG_RAW}};
    ID3D12Device_CreateUnorderedAccessView(d, words, NULL, &raw, cpu);
    cpu.ptr += increment;
    D3D12_UNORDERED_ACCESS_VIEW_DESC typed = {.Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                              .Buffer = {0, N, 0, 0, D3D12_BUFFER_UAV_FLAG_NONE}};
    ID3D12Device_CreateUnorderedAccessView(d, texels, NULL, &typed, cpu);
    D3D12_GPU_DESCRIPTOR_HANDLE table = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(heap);
    table.ptr += (views - 4) * increment;

    // The texture's upload, on the direct queue.
    ID3D12GraphicsCommandList *l = NULL;
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, direct_allocator, NULL,
                                          &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = texture, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = staging, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = fp};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    transition(l, texture, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    EXPECT(execute(direct, l, f, 1));

    // The dispatch on a compute list (its pipeline set at creation), with scale 3 and bias 5.
    ID3D12GraphicsCommandList *c = NULL;
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_COMPUTE, compute_allocator, pipeline,
                                          &IID_ID3D12GraphicsCommandList, (void **)&c) == S_OK);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(c, 1, &heap);
    ID3D12GraphicsCommandList_SetComputeRootSignature(c, root);
    const uint32_t constants[2] = {3, 5};
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(c, 0, 2, constants, 0);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(c, 1, table);
    ID3D12GraphicsCommandList_Dispatch(c, 1, 1, 1);
    EXPECT(execute(compute, c, f, 2));

    // Its results, copied on the direct queue.
    EXPECT(ID3D12CommandAllocator_Reset(direct_allocator) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(l, direct_allocator, NULL) == S_OK);
    transition(l, words, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(l, texels, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, words, 0, 4 * N);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 4 * N, texels, 0, 16 * N);
    transition(l, words, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    transition(l, texels, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    EXPECT(execute(direct, l, f, 3));
    EXPECT(check(readback, input, 3, 5));

    // Again on a direct list: the bias alone changed to 9, the result copied after a UAV barrier.
    EXPECT(ID3D12CommandAllocator_Reset(direct_allocator) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(l, direct_allocator, pipeline) == S_OK);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &heap);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(l, 0, 2, constants, 0);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 1, table);
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstant(l, 0, 9, 1);
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    D3D12_RESOURCE_BARRIER uav = {.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV, .UAV = {NULL}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &uav);
    transition(l, words, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(l, texels, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, words, 0, 4 * N);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 4 * N, texels, 0, 16 * N);
    EXPECT(execute(direct, l, f, 4));
    EXPECT(check(readback, input, 3, 9));

    // ExecuteIndirect of a dispatch signature: the second of two commands 16 bytes apart (1, 1, 1),
    // the first (0, 0, 0) dispatching nothing, the bias now 11.
    D3D12_INDIRECT_ARGUMENT_DESC argument = {.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH};
    D3D12_COMMAND_SIGNATURE_DESC sd = {.ByteStride = 16, .NumArgumentDescs = 1, .pArgumentDescs = &argument};
    ID3D12CommandSignature *signature = NULL;
    EXPECT(ID3D12Device_CreateCommandSignature(d, &sd, NULL, &IID_ID3D12CommandSignature, (void **)&signature) == S_OK);
    // A stride shorter than the arguments is refused.
    sd.ByteStride = 8;
    ID3D12CommandSignature *short_signature = NULL;
    EXPECT(ID3D12Device_CreateCommandSignature(d, &sd, NULL, &IID_ID3D12CommandSignature, (void **)&short_signature) == E_INVALIDARG);
    const uint32_t commands[8] = {0, 0, 0, 0, 1, 1, 1, 0};
    ID3D12Resource *arguments = buffer(d, D3D12_HEAP_TYPE_UPLOAD, sizeof commands, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *counts = buffer(d, D3D12_HEAP_TYPE_DEFAULT, sizeof commands, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(arguments && counts);
    EXPECT(ID3D12Resource_Map(arguments, 0, NULL, (void **)&mapped) == S_OK);
    memcpy(mapped, commands, sizeof commands);
    ID3D12Resource_Unmap(arguments, 0, NULL);
    EXPECT(ID3D12CommandAllocator_Reset(direct_allocator) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(l, direct_allocator, pipeline) == S_OK);
    transition(l, words, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    transition(l, texels, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &heap);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(l, 0, 2, constants, 0);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 1, table);
    // The direct dispatch waits for the copy at the compute stage. The empty indirect
    // dispatch still needs the copied counts at the indirect stage.
    ID3D12GraphicsCommandList_CopyBufferRegion(l, counts, 0, arguments, 0, sizeof commands);
    transition(l, counts, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    ID3D12GraphicsCommandList_ExecuteIndirect(l, signature, 1, counts, 0, NULL, 0);
    // Order the two writers, then allow the empty and nonempty commands to overlap.
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &uav);
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstant(l, 0, 11, 1);
    ID3D12GraphicsCommandList_ExecuteIndirect(l, signature, 2, counts, 0, NULL, 0);
    transition(l, words, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(l, texels, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, words, 0, 4 * N);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 4 * N, texels, 0, 16 * N);
    EXPECT(execute(direct, l, f, 5));
    EXPECT(check(readback, input, 3, 11));
    ID3D12Resource_Release(counts);
    ID3D12Resource_Release(arguments);
    ID3D12CommandSignature_Release(signature);

    // A dispatch without a root signature dispatches nothing, as Direct3D drops draws without
    // state: the list closes.
    EXPECT(ID3D12CommandAllocator_Reset(compute_allocator) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(c, compute_allocator, pipeline) == S_OK);
    ID3D12GraphicsCommandList_Dispatch(c, 1, 1, 1);
    EXPECT(ID3D12GraphicsCommandList_Close(c) == S_OK);

    ID3D12GraphicsCommandList_Release(c);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(compute_allocator);
    ID3D12CommandAllocator_Release(direct_allocator);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(compute);
    ID3D12CommandQueue_Release(direct);
    ID3D12DescriptorHeap_Release(heap);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(texels);
    ID3D12Resource_Release(words);
    ID3D12Resource_Release(staging);
    ID3D12Resource_Release(texture);
    ID3D12Resource_Release(source);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(cs);
    printf("dispatched on compute and direct lists\n");
    return 0;
}
