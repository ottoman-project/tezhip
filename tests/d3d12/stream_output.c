// Stream output: stream_output.hlsl's points, made from SV_VertexID and root constants
// (2, 3, 4, 5), captured with the declaration SV_Position (4) and VALUE (4), stride 32, rasterizing no stream:
// - through the vertex stage: 4 points in one list, then 2 more (first vertex 4, which SV_VertexID leaves out, as vkd3d's
//   test_vertex_id has Windows do) in a second, appended at the filled size the first stored (192 bytes);
// - through a geometry stage adding 100 to VALUE.w, into a buffer of two records, inside an SO_STATISTICS_STREAM0 query:
//   2 written of 4 needed, the filled size 64.
// The captured stages read root constants (the capture kernel's root block and heaps). MoltenVK has no stream output:
// E_NOTIMPL for the pipeline and the query heap.
// Arguments: stream_output.vs.dxbc and stream_output.gs.dxbc.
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

static void put(uint8_t *at, uint32_t value) { memcpy(at, &value, 4); }

// One RTS0 part in a container: 4 root constants at b0, visible to every stage, and ALLOW_STREAM_OUTPUT.
static size_t root_signature(uint8_t *out) {
    uint8_t part[48];
    put(part + 0, 1);
    put(part + 4, 1);
    put(part + 8, 24);
    put(part + 12, 0);
    put(part + 16, 48);
    put(part + 20, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT);
    put(part + 24, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS);
    put(part + 28, D3D12_SHADER_VISIBILITY_ALL);
    put(part + 32, 36);
    put(part + 36, 0);
    put(part + 40, 0);
    put(part + 44, 4);
    size_t total = 32 + 4 + 8 + sizeof part;
    memcpy(out, "DXBC", 4);
    memset(out + 4, 0, 16);
    put(out + 20, 1);
    put(out + 24, (uint32_t)total);
    put(out + 28, 1);
    put(out + 32, 36);
    memcpy(out + 36, "RTS0", 4);
    put(out + 40, sizeof part);
    memcpy(out + 44, part, sizeof part);
    return total;
}

static ID3D12Device *d;

static ID3D12Resource *buffer(D3D12_HEAP_TYPE type, UINT64 width, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = width, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    return ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &bd, state, NULL, &IID_ID3D12Resource, (void **)&r) == S_OK
               ? r
               : NULL;
}

static void barrier(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {.pResource = r, .Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                               .StateBefore = before, .StateAfter = after}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}

// Record k as the vertex stage makes it from vertex k (and the geometry stage's VALUE.w when `geometry`).
static int check_record(const float *r, unsigned k, int geometry, const char *what) {
    const float expected[8] = {2.0f * k, 3, 0, 1, (float)k, 4, 5, geometry ? 102.0f : 0.0f};
    for (int c = 0; c < 8; c++) {
        if (r[c] != expected[c]) {
            fprintf(stderr, "%s: record %u component %d is %g, expected %g\n", what, k, c, r[c], expected[c]);
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    size_t vs_size = 0, gs_size = 0;
    void *vs = read_file(argv[1], &vs_size), *gs = read_file(argv[2], &gs_size);
    EXPECT(vs && gs);
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    int metal = !target || !strcmp(target, "metal");
    uint8_t blob[128];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    const D3D12_SO_DECLARATION_ENTRY declaration[2] = {{0, "SV_Position", 0, 0, 4, 0}, {0, "VALUE", 0, 0, 4, 0}};
    const UINT strides[1] = {32};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root,
                                             .VS = {vs, vs_size},
                                             .StreamOutput = {declaration, 2, strides, 1, D3D12_SO_NO_RASTERIZED_STREAM},
                                             .SampleMask = UINT32_MAX,
                                             .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE,
                                                                 .DepthClipEnable = TRUE},
                                             .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT,
                                             .SampleDesc = {1, 0}};
    ID3D12PipelineState *vertex = NULL, *geometry = NULL;
    HRESULT hr = ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&vertex);
    D3D12_QUERY_HEAP_DESC qhd = {D3D12_QUERY_HEAP_TYPE_SO_STATISTICS, 1, 0};
    ID3D12QueryHeap *so_queries = NULL;
    HRESULT heap_hr = ID3D12Device_CreateQueryHeap(d, &qhd, &IID_ID3D12QueryHeap, (void **)&so_queries);
#ifndef __APPLE__
    metal = 1;   // both targets stream but MoltenVK
#endif
    if (!metal) {
        EXPECT(hr == E_NOTIMPL && !vertex && heap_hr == E_NOTIMPL);
        printf("stream_output: host Vulkan has none\n");
        return 0;
    }
    EXPECT(hr == S_OK && heap_hr == S_OK);
    pd.GS = (D3D12_SHADER_BYTECODE){gs, gs_size};
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&geometry) == S_OK);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    ID3D12Resource *so_a = buffer(D3D12_HEAP_TYPE_DEFAULT, 1024, D3D12_RESOURCE_STATE_STREAM_OUT);
    ID3D12Resource *so_b = buffer(D3D12_HEAP_TYPE_DEFAULT, 64, D3D12_RESOURCE_STATE_STREAM_OUT);
    ID3D12Resource *counters = buffer(D3D12_HEAP_TYPE_DEFAULT, 32, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *zeros = buffer(D3D12_HEAP_TYPE_UPLOAD, 32, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *readback = buffer(D3D12_HEAP_TYPE_READBACK, 2048, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(so_a && so_b && counters && zeros && readback);
    void *mapped = NULL;
    EXPECT(ID3D12Resource_Map(zeros, 0, NULL, &mapped) == S_OK);
    memset(mapped, 0, 32);
    ID3D12Resource_Unmap(zeros, 0, NULL);
    D3D12_GPU_VIRTUAL_ADDRESS counter_a = ID3D12Resource_GetGPUVirtualAddress(counters), counter_b = counter_a + 16;
    D3D12_STREAM_OUTPUT_BUFFER_VIEW view_a = {ID3D12Resource_GetGPUVirtualAddress(so_a), 1024, counter_a};
    D3D12_STREAM_OUTPUT_BUFFER_VIEW view_b = {ID3D12Resource_GetGPUVirtualAddress(so_b), 64, counter_b};
    D3D12_VIEWPORT viewport = {0, 0, 4, 4, 0, 1};
    D3D12_RECT scissor = {0, 0, 4, 4};
    const float constants[4] = {2, 3, 4, 5};
    ID3D12CommandList *lists[1];

    // The first list: the counters zeroed, four points through the vertex stage.
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, vertex, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, counters, 0, zeros, 0, 32);
    barrier(l, counters, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_STREAM_OUT);
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 4, constants, 0);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_POINTLIST);
    ID3D12GraphicsCommandList_SOSetTargets(l, 0, 1, &view_a);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    lists[0] = (ID3D12CommandList *)l;
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    // The second: two more points appended; then the geometry pipeline into two records' room, counted; then copies.
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(l, a, vertex) == S_OK);
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 4, constants, 0);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_POINTLIST);
    ID3D12GraphicsCommandList_SOSetTargets(l, 0, 1, &view_a);
    ID3D12GraphicsCommandList_DrawInstanced(l, 2, 1, 4, 0);
    ID3D12GraphicsCommandList_SetPipelineState(l, geometry);
    ID3D12GraphicsCommandList_SOSetTargets(l, 0, 1, &view_b);
    ID3D12GraphicsCommandList_BeginQuery(l, so_queries, D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0, 0);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    ID3D12GraphicsCommandList_EndQuery(l, so_queries, D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0, 0);
    ID3D12GraphicsCommandList_SOSetTargets(l, 0, 1, NULL);
    ID3D12GraphicsCommandList_ResolveQueryData(l, so_queries, D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0, 0, 1, readback, 1536);
    barrier(l, so_a, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barrier(l, so_b, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barrier(l, counters, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, so_a, 0, 1024);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 1024, so_b, 0, 64);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 1088, counters, 0, 32);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 2) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 2, NULL) == S_OK);

    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    uint32_t filled_a = 0, filled_b = 0;
    memcpy(&filled_a, bytes + 1088, 4);
    memcpy(&filled_b, bytes + 1088 + 16, 4);
    UINT64 statistics[2];
    memcpy(statistics, bytes + 1536, sizeof statistics);
    printf("stream_output: filled %u and %u bytes, %llu written of %llu\n", filled_a, filled_b, (unsigned long long)statistics[0],
           (unsigned long long)statistics[1]);
    if (getenv("SO_DUMP"))
        for (unsigned k = 0; k < 8; k++) {
            const float *r = (const float *)(bytes + 32 * k);
            printf("record %u: %g %g %g %g | %g %g %g %g\n", k, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
        }
    for (unsigned k = 0; k < 6; k++)
        if (check_record((const float *)(bytes + 32 * k), k < 4 ? k : k - 4, 0, "vertex stage")) return 1;
    for (unsigned k = 0; k < 2; k++)
        if (check_record((const float *)(bytes + 1024 + 32 * k), k, 1, "geometry stage")) return 1;
    EXPECT(filled_a == 192 && filled_b == 64);
    EXPECT(statistics[0] == 2 && statistics[1] == 4);
    ID3D12Resource_Unmap(readback, 0, NULL);
    return 0;
}
