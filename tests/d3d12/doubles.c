// Double-precision floating-point compute test (MakeDouble, SplitDouble, fmad/fadd, fabs,
// WaveActiveSum(double), and CBufRet.f64). Verifies bit-exact 53-bit double arithmetic on devices
// advertising DoublePrecisionFloatShaderOps, and verifies clean pipeline rejection on devices
// without double support (e.g. Metal).
// Argument: tests/d3d12/doubles.cs.dxil
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <math.h>
#include <stdint.h>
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

enum { LANES = 32 };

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

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    size_t cs_size = 0;
    void *cs = read_file(argv[1], &cs_size);
    EXPECT(cs);

    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);

    D3D12_FEATURE_DATA_D3D12_OPTIONS opts = {0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS, &opts, sizeof(opts)) == S_OK);

    D3D12_ROOT_PARAMETER params[3] = {
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV, .Descriptor = {0, 0}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV, .Descriptor = {0, 0}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV, .Descriptor = {0, 0}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL},
    };
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 3, .pParameters = params};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                            &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {cs, cs_size}};
    HRESULT hr = ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline);
    if (!opts.DoublePrecisionFloatShaderOps) {
        EXPECT(FAILED(hr) && !pipeline);
        printf("doubles: unsupported (rejected as expected)\n");
        ID3D12RootSignature_Release(root);
        ID3D10Blob_Release(blob);
        ID3D12Device_Release(d);
        free(cs);
        return 0;
    }
    EXPECT(hr == S_OK && pipeline);

    // Append a private part to exercise the compute container limit through
    // the consumer ABI without storing a multi-megabyte fixture.
    enum { limit = 2 * 1024 * 1024 };
    const uint32_t *header = cs;
    EXPECT(cs_size >= 32 && cs_size < limit - 12 && cs_size % 4 == 0);
    const unsigned parts = header[7];
    EXPECT(parts < 128 && 32 + 4 * parts <= cs_size);
    uint32_t *large = calloc(1, limit + 4);
    EXPECT(large);
    memcpy(large, cs, 32);
    large[6] = limit;
    large[7] = parts + 1;
    for (unsigned i = 0; i < parts; ++i) large[8 + i] = header[8 + i] + 4;
    large[8 + parts] = (uint32_t)cs_size + 4;
    memcpy(large + 9 + parts, header + 8 + parts, cs_size - 32 - 4 * parts);
    large[cs_size / 4 + 1] = 0x56495250; // PRIV
    large[cs_size / 4 + 2] = limit - (uint32_t)cs_size - 12;
    pd.CS = (D3D12_SHADER_BYTECODE){large, limit};
    ID3D12PipelineState *padded = NULL;
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&padded) == S_OK);
    ID3D12PipelineState_Release(padded);
    padded = NULL;
    pd.CS.BytecodeLength = large[6] = limit + 4;
    large[cs_size / 4 + 2] += 4;
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&padded) == E_INVALIDARG && !padded);
    free(large);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12Fence *f = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);

    ID3D12Resource *cbv = make_buffer(d, D3D12_HEAP_TYPE_UPLOAD, 256, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *in_buf = make_buffer(d, D3D12_HEAP_TYPE_UPLOAD, LANES * 8, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *out_buf = make_buffer(d, D3D12_HEAP_TYPE_DEFAULT, LANES * 24, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource *read_buf = make_buffer(d, D3D12_HEAP_TYPE_READBACK, LANES * 24, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(cbv && in_buf && out_buf && read_buf);

    // Choose values requiring >24 bits of mantissa precision (exact powers of two + small integers)
    // so any silent float32 downgrade would lose the low bits completely.
    const double base_val = 1099511627776.0; // 2^40
    const double scale_val = 1.0;
    double *cp = NULL;
    EXPECT(ID3D12Resource_Map(cbv, 0, NULL, (void **)&cp) == S_OK);
    cp[0] = base_val;
    cp[1] = scale_val;
    ID3D12Resource_Unmap(cbv, 0, NULL);

    double *ip = NULL;
    EXPECT(ID3D12Resource_Map(in_buf, 0, NULL, (void **)&ip) == S_OK);
    double expected_acc[LANES];
    double expected_sum = 0.0;
    for (int i = 0; i < LANES; ++i) {
        ip[i] = (double)(i + 1);
        expected_acc[i] = ip[i] * scale_val + base_val;
        expected_sum += expected_acc[i];
    }
    ID3D12Resource_Unmap(in_buf, 0, NULL);

    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(l, 0, ID3D12Resource_GetGPUVirtualAddress(cbv));
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(l, 1, ID3D12Resource_GetGPUVirtualAddress(in_buf));
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 2, ID3D12Resource_GetGPUVirtualAddress(out_buf));
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);

    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {.pResource = out_buf, .Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                               .StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                               .StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, read_buf, 0, out_buf, 0, LANES * 24);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);

    ID3D12CommandList *lists[1] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    while (ID3D12Fence_GetCompletedValue(f) < 1) {}

    double *got = NULL;
    EXPECT(ID3D12Resource_Map(read_buf, 0, NULL, (void **)&got) == S_OK);
    int wrong = 0;
    for (int i = 0; i < LANES; ++i) {
        double want_diff = fabs(expected_sum - expected_acc[i]);
        if (got[3 * i + 0] != expected_acc[i] || got[3 * i + 1] != expected_sum || got[3 * i + 2] != want_diff) {
            fprintf(stderr, "lane %d: got (%.1f, %.1f, %.1f), want (%.1f, %.1f, %.1f)\n", i,
                    got[3 * i + 0], got[3 * i + 1], got[3 * i + 2], expected_acc[i], expected_sum, want_diff);
            wrong++;
        }
    }
    ID3D12Resource_Unmap(read_buf, 0, NULL);
    printf("doubles: %d wrong\n", wrong);

    ID3D12Resource_Release(read_buf);
    ID3D12Resource_Release(out_buf);
    ID3D12Resource_Release(in_buf);
    ID3D12Resource_Release(cbv);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12Fence_Release(f);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    ID3D10Blob_Release(blob);
    ID3D12Device_Release(d);
    free(cs);
    return wrong != 0;
}
