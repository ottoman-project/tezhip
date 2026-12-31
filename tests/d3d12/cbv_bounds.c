// Dynamic constant-buffer indexing through root CBVs (b0: 4096 rows, b1: 16 rows) and a
// descriptor-table CBV (b2: 16 rows). Verifies in-bounds loads, declared-size boundaries,
// 32-bit byte-offset wrapping (0x10000000), high-bit indices (0x80000000, 0xffffffff), and
// inactive-lane bitcast-float indices (0x0f800000) against safely allocated 64 KiB backing memory.
// Argument: tests/d3d12/cbv_bounds.cs.dxil
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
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

enum { LANES = 16, BIG_ROWS = 4096, SMALL_ROWS = 16, TABLE_ROWS = 16 };

static uint32_t big_word(uint32_t row, uint32_t lane) { return 0x10000000u | (row << 4) | lane; }
static uint32_t small_word(uint32_t row, uint32_t lane) { return 0x20000000u | (row << 4) | lane; }
static uint32_t table_word(uint32_t row, uint32_t lane) { return 0x30000000u | (row << 4) | lane; }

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

    // Root signature: param 0 root CBV b0, param 1 root CBV b1, param 2 descriptor table (CBV b2),
    // param 3 root SRV t0, param 4 root UAV u0.
    D3D12_DESCRIPTOR_RANGE table_range = {D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 1, 2, 0, 0};
    D3D12_ROOT_PARAMETER params[5] = {
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV, .Descriptor = {0, 0}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV, .Descriptor = {1, 0}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, .DescriptorTable = {1, &table_range}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV, .Descriptor = {0, 0}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV, .Descriptor = {0, 0}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL},
    };
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 5, .pParameters = params};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                            &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {cs, cs_size}};
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12Fence *f = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);

    // Safely allocated 64 KiB backing buffers for each CBV; b1 and b2 carry 0xdeadbeef sentinels
    // past row 15 so out-of-bounds reads past the declared 16-row size are caught even in-buffer.
    const UINT64 cbv_bytes = BIG_ROWS * 16;
    ID3D12Resource *big_buf = make_buffer(d, D3D12_HEAP_TYPE_UPLOAD, cbv_bytes, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *small_buf = make_buffer(d, D3D12_HEAP_TYPE_UPLOAD, cbv_bytes, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *table_buf = make_buffer(d, D3D12_HEAP_TYPE_UPLOAD, cbv_bytes, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *idx_buf = make_buffer(d, D3D12_HEAP_TYPE_UPLOAD, LANES * 16, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *out_buf = make_buffer(d, D3D12_HEAP_TYPE_DEFAULT, LANES * 16, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource *read_buf = make_buffer(d, D3D12_HEAP_TYPE_READBACK, LANES * 16, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(big_buf && small_buf && table_buf && idx_buf && out_buf && read_buf);

    uint32_t *p = NULL;
    EXPECT(ID3D12Resource_Map(big_buf, 0, NULL, (void **)&p) == S_OK);
    for (uint32_t r = 0; r < BIG_ROWS; ++r)
        for (uint32_t c = 0; c < 4; ++c) p[4 * r + c] = big_word(r, c);
    ID3D12Resource_Unmap(big_buf, 0, NULL);

    EXPECT(ID3D12Resource_Map(small_buf, 0, NULL, (void **)&p) == S_OK);
    for (uint32_t r = 0; r < BIG_ROWS; ++r)
        for (uint32_t c = 0; c < 4; ++c) p[4 * r + c] = r < SMALL_ROWS ? small_word(r, c) : 0xdeadbeefu;
    ID3D12Resource_Unmap(small_buf, 0, NULL);

    EXPECT(ID3D12Resource_Map(table_buf, 0, NULL, (void **)&p) == S_OK);
    for (uint32_t r = 0; r < BIG_ROWS; ++r)
        for (uint32_t c = 0; c < 4; ++c) p[4 * r + c] = r < TABLE_ROWS ? table_word(r, c) : 0xbadc0de0u;
    ID3D12Resource_Unmap(table_buf, 0, NULL);

    // (r0 for BigCbv, r1 for SmallCbv, r2 for TableCbv, active flag for inactive-lane pattern)
    const uint32_t cases[LANES][4] = {
        {0u,          0u,          0u,          1u},
        {1u,          1u,          1u,          0u},
        {9u,          7u,          7u,          1u},
        {35u,         15u,         15u,         0u},
        {4095u,       16u,         16u,         1u},
        {4096u,       17u,         17u,         0u},
        {4097u,       31u,         31u,         1u},
        {65536u,      4095u,       4095u,       0u},
        {0x0f800000u, 0x0f800000u, 0x0f800000u, 0u},
        {0x0ffffff0u, 0x0ffffff0u, 0x0ffffff0u, 1u},
        {0x10000000u, 0x10000000u, 0x10000000u, 0u},
        {0x10000001u, 0x10000001u, 0x10000001u, 1u},
        {0x7fffffffu, 0x7fffffffu, 0x7fffffffu, 0u},
        {0x80000000u, 0x80000000u, 0x80000000u, 1u},
        {0xfffffffeu, 0xfffffffeu, 0xfffffffeu, 0u},
        {0xffffffffu, 0xffffffffu, 0xffffffffu, 1u},
    };
    EXPECT(ID3D12Resource_Map(idx_buf, 0, NULL, (void **)&p) == S_OK);
    memcpy(p, cases, sizeof cases);
    ID3D12Resource_Unmap(idx_buf, 0, NULL);

    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 1,
                                     .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *heap = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap) == S_OK);
    D3D12_CONSTANT_BUFFER_VIEW_DESC cbv_desc = {
        .BufferLocation = ID3D12Resource_GetGPUVirtualAddress(table_buf),
        .SizeInBytes = TABLE_ROWS * 16,
    };
    ID3D12Device_CreateConstantBufferView(d, &cbv_desc, ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap));

    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetPipelineState(l, pipeline);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &heap);
    ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(l, 0, ID3D12Resource_GetGPUVirtualAddress(big_buf));
    ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(l, 1, ID3D12Resource_GetGPUVirtualAddress(small_buf));
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 2, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(heap));
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(l, 3, ID3D12Resource_GetGPUVirtualAddress(idx_buf));
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 4, ID3D12Resource_GetGPUVirtualAddress(out_buf));
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);

    D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                      .Transition = {out_buf, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, read_buf, 0, out_buf, 0, LANES * 16);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    const uint32_t *got = NULL;
    EXPECT(ID3D12Resource_Map(read_buf, 0, NULL, (void **)&got) == S_OK);
    int wrong = 0;
    for (uint32_t i = 0; i < LANES; ++i) {
        const uint32_t r0 = cases[i][0], r1 = cases[i][1], r2 = cases[i][2], active = cases[i][3];
        const uint32_t masked_r0 = ((r0 << 4) + 8u) >> 4;
        const uint32_t exp[4] = {
            r0 < BIG_ROWS ? big_word(r0, 2) : 0u,
            r1 < SMALL_ROWS ? small_word(r1, 0) : 0u,
            r2 < TABLE_ROWS ? table_word(r2, 0) : 0u,
            active ? (masked_r0 < BIG_ROWS ? big_word(masked_r0, 2) : 0u) : 0x12345678u,
        };
        for (uint32_t c = 0; c < 4; ++c) {
            if (got[4 * i + c] != exp[c]) {
                fprintf(stderr, "lane %u col %u: got 0x%08x expected 0x%08x (r0=0x%x r1=0x%x r2=0x%x active=%u)\n",
                        i, c, got[4 * i + c], exp[c], r0, r1, r2, active);
                wrong++;
            }
        }
    }
    ID3D12Resource_Unmap(read_buf, 0, NULL);

    ID3D12DescriptorHeap_Release(heap);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12Resource_Release(read_buf);
    ID3D12Resource_Release(out_buf);
    ID3D12Resource_Release(idx_buf);
    ID3D12Resource_Release(table_buf);
    ID3D12Resource_Release(small_buf);
    ID3D12Resource_Release(big_buf);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    ID3D10Blob_Release(blob);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(cs);
    printf("cbv_bounds: %d wrong\n", wrong);
    return wrong != 0;
}
