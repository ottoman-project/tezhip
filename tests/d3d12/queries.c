// Query heaps: occlusion queries and timestamps. Query 0 counts a quad drawn
// over an 8 x 4 target (32 samples), query 1 nothing, query 2 is never issued; timestamps 0 and 1
// bracket the draw and timestamp 2 is never written. ResolveQueryData writes every result over a
// buffer filled with 0xab bytes: issued ones copied, the others zeros. Timestamps increase, at
// GetTimestampFrequency's rate. MoltenVK's timestamps are unreliable (vkd3d marks them a bug), so
// host Vulkan checks occlusion and the frequency alone.
// Pipeline statistics: query 0 counts two instances of the strip (8 vertices, 4 triangles, two
// layers of the target's 32 pixels) and three groups of 8 threads, query 1 nothing, query 2 is
// never issued; resolved over 0xab bytes too.
// Arguments: constants.vs.dxbc and constants.ps.dxbc (a quad strip, its color from root
// constants), count.cs.dxbc (4 x 2 threads doing nothing).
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

enum { W = 8, H = 4 };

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

// One RTS0 part: 8 root constants at b0, visible to the pixel stage.
static size_t root_signature(uint8_t *out) {
    uint8_t part[48];
    put(part + 0, 1);
    put(part + 4, 1);
    put(part + 8, 24);
    put(part + 12, 0);
    put(part + 16, 48);
    put(part + 20, 0);
    put(part + 24, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS);
    put(part + 28, D3D12_SHADER_VISIBILITY_PIXEL);
    put(part + 32, 36);
    put(part + 36, 0);
    put(part + 40, 0);
    put(part + 44, 8);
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

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    size_t vs_size = 0, ps_size = 0, cs_size = 0;
    void *vs = read_file(argv[1], &vs_size), *ps = read_file(argv[2], &ps_size), *cs = read_file(argv[3], &cs_size);
    EXPECT(vs && ps && cs);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    int metal = !target || !strcmp(target, "metal");
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    UINT64 frequency = 0;
    EXPECT(ID3D12CommandQueue_GetTimestampFrequency(q, &frequency) == S_OK && frequency >= 1000000);

    uint8_t blob[128];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root,
                                             .VS = {vs, vs_size},
                                             .PS = {ps, ps_size},
                                             .SampleMask = UINT32_MAX,
                                             .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE,
                                                                 .DepthClipEnable = TRUE},
                                             .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
                                             .NumRenderTargets = 1,
                                             .RTVFormats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                             .SampleDesc = {1, 0}};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    // A root signature of no parameters for the compute pipeline: one RTS0 1.0 part of its header
    // alone (version, parameters and their offset, static samplers and theirs, flags).
    uint8_t empty[36 + 8 + 24] = {0};
    memcpy(empty, "DXBC", 4);
    put(empty + 20, 1);
    put(empty + 24, sizeof empty);
    put(empty + 28, 1);
    put(empty + 32, 36);
    memcpy(empty + 36, "RTS0", 4);
    put(empty + 40, 24);
    put(empty + 44, 1);
    put(empty + 52, 24);
    put(empty + 60, 24);
    ID3D12RootSignature *bare = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, empty, sizeof empty, &IID_ID3D12RootSignature, (void **)&bare) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {.pRootSignature = bare, .CS = {cs, cs_size}};
    ID3D12PipelineState *counter = NULL;
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &cd, &IID_ID3D12PipelineState, (void **)&counter) == S_OK);

    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *rt = NULL, *results = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&rt) == S_OK);
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 64, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&results) == S_OK);
    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&bytes) == S_OK);
    memset(bytes, 0xab, 64);
    ID3D12Resource_Unmap(results, 0, NULL);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *rtvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    ID3D12Device_CreateRenderTargetView(d, rt, NULL, rtv);

    D3D12_QUERY_HEAP_DESC occlusion_desc = {D3D12_QUERY_HEAP_TYPE_OCCLUSION, 3, 0};
    D3D12_QUERY_HEAP_DESC timestamp_desc = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP, metal ? 8192 : 3, 0};
    // On Metal its queries cross two of its counter sample buffers, 4,096 samples each.
    const UINT stamp = metal ? 4095 : 0;
    D3D12_QUERY_HEAP_DESC statistics_desc = {D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS, 3, 0};
    ID3D12QueryHeap *occlusion = NULL, *timestamps = NULL, *statistics = NULL;
    EXPECT(ID3D12Device_CreateQueryHeap(d, &statistics_desc, &IID_ID3D12QueryHeap, (void **)&statistics) == S_OK);
    ID3D12Resource *counted = NULL;
    D3D12_RESOURCE_DESC sd = bd;
    sd.Width = 3 * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS);
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &sd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&counted) == S_OK);
    EXPECT(ID3D12Resource_Map(counted, 0, NULL, (void **)&bytes) == S_OK);
    memset(bytes, 0xab, (size_t)sd.Width);
    ID3D12Resource_Unmap(counted, 0, NULL);
    EXPECT(ID3D12Device_CreateQueryHeap(d, &occlusion_desc, &IID_ID3D12QueryHeap, (void **)&occlusion) == S_OK);
    EXPECT(ID3D12Device_CreateQueryHeap(d, &timestamp_desc, &IID_ID3D12QueryHeap, (void **)&timestamps) == S_OK);

    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv, FALSE, NULL);
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    const uint32_t constants[8] = {0};
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, constants, 0);
    ID3D12GraphicsCommandList_EndQuery(l, timestamps, D3D12_QUERY_TYPE_TIMESTAMP, stamp);
    ID3D12GraphicsCommandList_BeginQuery(l, occlusion, D3D12_QUERY_TYPE_OCCLUSION, 0);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    ID3D12GraphicsCommandList_EndQuery(l, occlusion, D3D12_QUERY_TYPE_OCCLUSION, 0);
    ID3D12GraphicsCommandList_EndQuery(l, timestamps, D3D12_QUERY_TYPE_TIMESTAMP, stamp + 1);
    ID3D12GraphicsCommandList_BeginQuery(l, occlusion, D3D12_QUERY_TYPE_OCCLUSION, 1);
    ID3D12GraphicsCommandList_EndQuery(l, occlusion, D3D12_QUERY_TYPE_OCCLUSION, 1);
    ID3D12GraphicsCommandList_ResolveQueryData(l, occlusion, D3D12_QUERY_TYPE_OCCLUSION, 0, 3, results, 0);
    ID3D12GraphicsCommandList_ResolveQueryData(l, timestamps, D3D12_QUERY_TYPE_TIMESTAMP, stamp, 3, results, 32);
    ID3D12GraphicsCommandList_BeginQuery(l, statistics, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 2, 0, 0);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, bare);
    ID3D12GraphicsCommandList_SetPipelineState(l, counter);
    ID3D12GraphicsCommandList_Dispatch(l, 3, 1, 1);
    ID3D12GraphicsCommandList_EndQuery(l, statistics, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0);
    ID3D12GraphicsCommandList_BeginQuery(l, statistics, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 1);
    ID3D12GraphicsCommandList_EndQuery(l, statistics, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 1);
    ID3D12GraphicsCommandList_ResolveQueryData(l, statistics, D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0, 3, counted, 0);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    UINT64 *values = NULL;
    EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&values) == S_OK);
    printf("occlusion %llu %llu %llu, timestamps %llu %llu %llu at %llu Hz\n", (unsigned long long)values[0],
           (unsigned long long)values[1], (unsigned long long)values[2], (unsigned long long)values[4],
           (unsigned long long)values[5], (unsigned long long)values[6], (unsigned long long)frequency);
    EXPECT(values[0] == W * H && values[1] == 0 && values[2] == 0);
    EXPECT(values[6] == 0);
    if (metal) EXPECT(values[4] != 0 && values[4] <= values[5] && values[5] - values[4] < frequency);
    ID3D12Resource_Unmap(results, 0, NULL);

    D3D12_QUERY_DATA_PIPELINE_STATISTICS *s = NULL;
    EXPECT(ID3D12Resource_Map(counted, 0, NULL, (void **)&s) == S_OK);
    printf("statistics: %llu vertices, %llu primitives, %llu vs, %llu clipper in, %llu out, %llu ps, %llu cs\n",
           (unsigned long long)s[0].IAVertices, (unsigned long long)s[0].IAPrimitives, (unsigned long long)s[0].VSInvocations,
           (unsigned long long)s[0].CInvocations, (unsigned long long)s[0].CPrimitives, (unsigned long long)s[0].PSInvocations,
           (unsigned long long)s[0].CSInvocations);
    EXPECT(s[0].IAVertices == 8 && s[0].IAPrimitives == 4 && s[0].VSInvocations == 8);
    EXPECT(s[0].CInvocations == 4 && s[0].CPrimitives == 4 && s[0].PSInvocations == 2 * W * H);
    EXPECT(s[0].GSInvocations == 0 && s[0].GSPrimitives == 0 && s[0].HSInvocations == 0 && s[0].DSInvocations == 0);
    EXPECT(s[0].CSInvocations == 3 * 8);
    static const D3D12_QUERY_DATA_PIPELINE_STATISTICS zero = {0};
    EXPECT(!memcmp(&s[1], &zero, sizeof zero) && !memcmp(&s[2], &zero, sizeof zero));
    ID3D12Resource_Unmap(counted, 0, NULL);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12QueryHeap_Release(statistics);
    ID3D12Resource_Release(counted);
    ID3D12PipelineState_Release(counter);
    ID3D12RootSignature_Release(bare);
    ID3D12QueryHeap_Release(timestamps);
    ID3D12QueryHeap_Release(occlusion);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12Resource_Release(results);
    ID3D12Resource_Release(rt);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(vs);
    free(ps);
    free(cs);
    return 0;
}
