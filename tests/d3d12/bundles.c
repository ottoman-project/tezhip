// Bundles: a bundle made with an initial pipeline sets the strip topology and
// green through root constants, then draws a quad over target 0. The direct list gives it the
// targets, viewport, scissor and root signature (inherited), executes it, then sets blue and draws
// over target 1 with neither pipeline nor topology of its own: the bundle's stay set. A bundle
// refuses a clear (E_INVALIDARG at Close), lists refuse to execute an open bundle, and a bundle's
// type is BUNDLE.
// Arguments: constants.vs.dxbc and constants.ps.dxbc (a quad strip, its color from root constants).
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

enum { W = 4, H = 4, PITCH = 256 };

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

// Root constants of a color: its floats, then 1.0's bits as the alpha word.
static void color(uint32_t out[8], float r, float g, float b) {
    float rgb[4] = {r, g, b, 0}, one = 1;
    memset(out, 0, 32);
    memcpy(out, rgb, 16);
    memcpy(&out[4], &one, 4);
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    size_t vs_size = 0, ps_size = 0;
    void *vs = read_file(argv[1], &vs_size), *ps = read_file(argv[2], &ps_size);
    EXPECT(vs && ps);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL, *ba = NULL;
    ID3D12GraphicsCommandList *l = NULL, *b = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_BUNDLE, &IID_ID3D12CommandAllocator, (void **)&ba) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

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

    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *targets[2] = {NULL, NULL}, *results = NULL;
    for (int i = 0; i < 2; ++i)
        EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                    &IID_ID3D12Resource, (void **)&targets[i]) == S_OK);
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 2 * PITCH * H, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&results) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 2};
    ID3D12DescriptorHeap *rtvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[2];
    rtv[0] = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    rtv[1].ptr = rtv[0].ptr + ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (int i = 0; i < 2; ++i) ID3D12Device_CreateRenderTargetView(d, targets[i], NULL, rtv[i]);

    // The bundle: topology, green, a quad; made with the pipeline.
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_BUNDLE, ba, pipeline, &IID_ID3D12GraphicsCommandList,
                                          (void **)&b) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_GetType(b) == D3D12_COMMAND_LIST_TYPE_BUNDLE);
    uint32_t constants[8];
    color(constants, 0, 1, 0);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(b, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(b, 0, 8, constants, 0);
    ID3D12GraphicsCommandList_DrawInstanced(b, 4, 1, 0, 0);
    ID3D12GraphicsCommandList_BeginEvent(b, 0, "marker", 7);
    ID3D12GraphicsCommandList_EndEvent(b);

    // The direct list: an open bundle is refused, then the closed one runs.
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    ID3D12GraphicsCommandList_ExecuteBundle(l, b);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == E_INVALIDARG);
    EXPECT(ID3D12GraphicsCommandList_Close(b) == S_OK);
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK && ID3D12GraphicsCommandList_Reset(l, a, NULL) == S_OK);
    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    const float red[4] = {1, 0, 0, 1};
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv[0], red, 0, NULL);
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv[1], red, 0, NULL);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv[0], FALSE, NULL);
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_ExecuteBundle(l, b);
    // The bundle's pipeline and topology stay set.
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv[1], FALSE, NULL);
    color(constants, 0, 0, 1);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, constants, 0);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    for (int i = 0; i < 2; ++i) {
        D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                          .Transition = {targets[i], 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE}};
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION to = {.pResource = results, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                          .PlacedFootprint = {(UINT64)i * PITCH * H, {DXGI_FORMAT_R32G32B32A32_FLOAT, W, H, 1, PITCH}}};
        D3D12_TEXTURE_COPY_LOCATION from = {.pResource = targets[i], .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    }
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&bytes) == S_OK);
    for (int i = 0; i < 2; ++i)
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const float *texel = (const float *)(bytes + i * PITCH * H + y * PITCH + x * 16);
                float want_g = i == 0 ? 1 : 0, want_b = i == 1 ? 1 : 0;
                if (texel[0] != 0 || texel[1] != want_g || texel[2] != want_b || texel[3] != 1) {
                    fprintf(stderr, "target %d texel (%d, %d): %g %g %g %g\n", i, x, y, texel[0], texel[1], texel[2], texel[3]);
                    return 1;
                }
            }
    ID3D12Resource_Unmap(results, 0, NULL);

    // A bundle may not clear.
    EXPECT(ID3D12CommandAllocator_Reset(ba) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(b, ba, NULL) == S_OK);
    ID3D12GraphicsCommandList_ClearRenderTargetView(b, rtv[0], red, 0, NULL);
    EXPECT(ID3D12GraphicsCommandList_Close(b) == E_INVALIDARG);

    ID3D12GraphicsCommandList_Release(b);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(ba);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12Resource_Release(results);
    ID3D12Resource_Release(targets[1]);
    ID3D12Resource_Release(targets[0]);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(vs);
    free(ps);
    printf("d3d12 bundles: ok\n");
    return 0;
}
