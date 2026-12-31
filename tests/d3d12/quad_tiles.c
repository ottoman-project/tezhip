// SM 6.6 compute quads. Verify the complete group in logical index order, independently
// of how the GPU schedules its waves. Arguments are the flat, grid and slices DXIL files.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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

static ID3D12Resource *make_buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 size, D3D12_RESOURCE_FLAGS flags,
                                   D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = size, .Height = 1,
                                .DepthOrArraySize = 1, .MipLevels = 1, .SampleDesc = {1, 0},
                                .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = flags};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL,
                                             &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static int run(ID3D12Device *d, const char *path, unsigned width, unsigned height, unsigned depth) {
    const unsigned threads = width * height * depth;
    EXPECT(threads <= 96);
    const unsigned bytes = 3 * 4 * 2 * threads * 32;
    size_t cs_size = 0;
    void *cs = read_file(path, &cs_size);
    EXPECT(cs);

    D3D12_ROOT_PARAMETER params[] = {
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV, .Descriptor = {0, 0}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL},
    };
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 1, .pParameters = params};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                            &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {cs, cs_size}};
    HRESULT hr = ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline);
    EXPECT(hr == S_OK && pipeline);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12Fence *f = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);

    ID3D12Resource *out_buf = make_buffer(d, D3D12_HEAP_TYPE_DEFAULT, bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource *read_buf = make_buffer(d, D3D12_HEAP_TYPE_READBACK, bytes, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(out_buf && read_buf);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 0, ID3D12Resource_GetGPUVirtualAddress(out_buf));
    ID3D12GraphicsCommandList_Dispatch(l, 3, 4, 2);
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {.pResource = out_buf, .Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                               .StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                               .StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, read_buf, 0, out_buf, 0, bytes);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);

    ID3D12CommandList *lists[1] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    uint32_t *got = NULL;
    EXPECT(ID3D12Resource_Map(read_buf, 0, NULL, (void **)&got) == S_OK);
    const unsigned step = height == 1 ? 2 : width;
    for (unsigned tile = 0; tile < 3 * 4 * 2; ++tile) {
        unsigned char seen[96] = {0};
        for (unsigned i = 0; i < threads; ++i) {
            const uint32_t *v = got + (tile * threads + i) * 8;
            const unsigned x = i % width, y = (i / width) % height, z = i / (width * height);
            const unsigned row = (i / step) & 1;
            const unsigned corner = i - (x & 1) - row * step;
            const unsigned lane = (i + 1) & 3;
            EXPECT(v[0] < threads && !seen[v[0]]);
            seen[v[0]] = 1;
            EXPECT(v[1] == (i ^ 1));
            EXPECT(v[2] == corner + (x & 1) + (1 - row) * step);
            EXPECT(v[3] == corner + (1 - (x & 1)) + (1 - row) * step);
            EXPECT(v[4] == corner + 1 + step);
            EXPECT(v[5] == corner + (lane & 1) + (lane >> 1) * step);
            EXPECT((v[6] & 0xffffff) == (x | (y << 8) | (z << 16)));
            EXPECT(((v[6] >> 24) & 3) == (x & 1) + 2 * row);
            EXPECT((v[7] & 255) == tile % 3 * width + x);
            EXPECT(((v[7] >> 8) & 255) == tile / 3 % 4 * height + y);
            EXPECT(((v[7] >> 16) & 255) == tile / 12 * depth + z);
            EXPECT((v[7] >> 24) == 1 + 2 * step);
        }
    }
    printf("quad tiles %ux%ux%u: %u results verified\n", width, height, depth, threads * 24);
    ID3D12Resource_Unmap(read_buf, 0, NULL);

    ID3D12Resource_Release(read_buf);
    ID3D12Resource_Release(out_buf);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12Fence_Release(f);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    ID3D10Blob_Release(blob);
    free(cs);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 waves = {0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS1, &waves, sizeof waves) == S_OK);
    if (waves.WaveOps) {
        EXPECT(run(d, argv[1], 64, 1, 1) == 0);
        EXPECT(run(d, argv[2], 8, 8, 1) == 0);
        EXPECT(run(d, argv[3], 6, 8, 2) == 0);
    } else {
        puts("compute waves unavailable");
    }
    ID3D12Device_Release(d);
    return 0;
}
