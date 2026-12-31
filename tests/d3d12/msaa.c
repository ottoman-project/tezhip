// Multisampling: a 4-sample target cleared to (0, 0, 1, 1), a quad drawn over
// it in (1, 0, 0, 1) by a pipeline whose sample mask covers 2 samples of the 4 (0x5), then
// ResolveSubresource into a single-sampled texture: every texel is the samples' average,
// (0.5, 0, 0.5, 1). The mask applies on both targets (Metal through the pixel stage). Also the
// quality levels CheckFeatureSupport answers. The same through typeless textures resolved as sRGB,
// whose averages are of linear values (188, where the encoded values' is 127.5).
// Arguments: constants.vs.dxbc and constants.ps.dxbc (a quad strip, its color from root constants).
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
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

enum { W = 8, H = 4, PITCH = 256 };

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

static UINT quality_levels(ID3D12Device *d, DXGI_FORMAT format, UINT samples) {
    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels = {.Format = format, .SampleCount = samples};
    if (ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof levels) != S_OK) return 99;
    return levels.NumQualityLevels;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    size_t vs_size = 0, ps_size = 0;
    void *vs = read_file(argv[1], &vs_size), *ps = read_file(argv[2], &ps_size);
    EXPECT(vs && ps);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);

    // One sample is every format's one level, even UNKNOWN's; 4 a rendered format's; 8 host Vulkan's alone, where
    // its host has them (MoltenVK does not on Apple GPUs).
    EXPECT(quality_levels(d, DXGI_FORMAT_UNKNOWN, 1) == 1 && quality_levels(d, DXGI_FORMAT_BC1_UNORM, 1) == 1);
    EXPECT(quality_levels(d, DXGI_FORMAT_R32G32B32A32_FLOAT, 4) == 1 && quality_levels(d, DXGI_FORMAT_D32_FLOAT, 4) == 1);
    EXPECT(quality_levels(d, DXGI_FORMAT_BC1_UNORM, 4) == 0);
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    const int metal = !target || !strcmp(target, "metal");
    const UINT eight = quality_levels(d, DXGI_FORMAT_R8G8B8A8_UNORM, 8);
    EXPECT(eight == quality_levels(d, DXGI_FORMAT_D32_FLOAT, 8) && eight <= (metal ? 0 : 1) && quality_levels(d, DXGI_FORMAT_BC1_UNORM, 8) == 0);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    uint8_t blob[128];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root,
                                             .VS = {vs, vs_size},
                                             .PS = {ps, ps_size},
                                             .SampleMask = 0x5,
                                             .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE,
                                                                 .DepthClipEnable = TRUE},
                                             .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
                                             .NumRenderTargets = 1,
                                             .RTVFormats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                             .SampleDesc = {4, 0}};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    // Standard patterns are what every device has.
    ID3D12PipelineState *standard = NULL;
    pd.SampleDesc.Quality = D3D12_STANDARD_MULTISAMPLE_PATTERN;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&standard) == S_OK);
    ID3D12PipelineState_Release(standard);
    pd.SampleDesc.Quality = 0;
    // Eight samples where the quality levels say so.
    ID3D12PipelineState *refused = NULL;
    pd.SampleDesc.Count = 8;
    EXPECT(FAILED(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&refused)) == !eight && !refused == !eight);
    if (refused) ID3D12PipelineState_Release(refused);
    ID3D12PipelineState *encoded = NULL;
    pd.SampleDesc.Count = 4;
    pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&encoded) == S_OK);
    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS loose = {.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS, .SampleCount = 4};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &loose, sizeof loose) == S_OK && loose.NumQualityLevels == 1);

    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {4, D3D12_STANDARD_MULTISAMPLE_PATTERN},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *ms = NULL, *single = NULL, *results = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&ms) == S_OK);
    td.SampleDesc = (DXGI_SAMPLE_DESC){1, 0};
    td.Flags = D3D12_RESOURCE_FLAG_NONE;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RESOLVE_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&single) == S_OK);
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 2 * PITCH * H, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&results) == S_OK);
    ID3D12Resource *many = NULL, *whole = NULL;
    td.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RESOLVE_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&whole) == S_OK);
    td.SampleDesc = (DXGI_SAMPLE_DESC){4, D3D12_STANDARD_MULTISAMPLE_PATTERN};
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&many) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 2};
    ID3D12DescriptorHeap *rtvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    ID3D12Device_CreateRenderTargetView(d, ms, NULL, rtv);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv2 = {rtv.ptr + ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV)};
    D3D12_RENDER_TARGET_VIEW_DESC vd = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, .ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS};
    ID3D12Device_CreateRenderTargetView(d, many, &vd, rtv2);

    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    const float blue[4] = {0, 0, 1, 1};
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, blue, 0, NULL);
    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv, FALSE, NULL);
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    float red[4] = {1, 0, 0, 0};
    uint32_t constants[8] = {0};
    memcpy(constants, red, sizeof red);
    float one = 1;
    memcpy(&constants[4], &one, 4);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, constants, 0);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                      .Transition = {ms, 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    ID3D12GraphicsCommandList_ResolveSubresource(l, single, 0, ms, 0, DXGI_FORMAT_R32G32B32A32_FLOAT);
    barrier.Transition = (D3D12_RESOURCE_TRANSITION_BARRIER){single, 0, D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = results, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                      .PlacedFootprint = {0, {DXGI_FORMAT_R32G32B32A32_FLOAT, W, H, 1, PITCH}}};
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = single, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    ID3D12GraphicsCommandList_SetPipelineState(l, encoded);
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv2, blue, 0, NULL);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv2, FALSE, NULL);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    barrier.Transition = (D3D12_RESOURCE_TRANSITION_BARRIER){many, 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    ID3D12GraphicsCommandList_ResolveSubresource(l, whole, 0, many, 0, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    barrier.Transition = (D3D12_RESOURCE_TRANSITION_BARRIER){whole, 0, D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    to.PlacedFootprint = (D3D12_PLACED_SUBRESOURCE_FOOTPRINT){PITCH * H, {DXGI_FORMAT_R8G8B8A8_UNORM, W, H, 1, PITCH}};
    from.pResource = whole;
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&bytes) == S_OK);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const uint8_t *texel = bytes + (H + y) * PITCH + 4 * x;
            if (abs(texel[0] - 188) > 1 || texel[1] != 0 || abs(texel[2] - 188) > 1 || texel[3] != 255) {
                fprintf(stderr, "sRGB texel (%d, %d): %d %d %d %d\n", x, y, texel[0], texel[1], texel[2], texel[3]);
                return 1;
            }
        }
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const float *texel = (const float *)(bytes + y * PITCH + x * 16);
            if (fabsf(texel[0] - 0.5f) > 1e-3f || texel[1] != 0 || fabsf(texel[2] - 0.5f) > 1e-3f || texel[3] != 1) {
                fprintf(stderr, "texel (%d, %d): %g %g %g %g\n", x, y, texel[0], texel[1], texel[2], texel[3]);
                return 1;
            }
        }
    }
    ID3D12Resource_Unmap(results, 0, NULL);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12Resource_Release(many);
    ID3D12Resource_Release(whole);
    ID3D12PipelineState_Release(encoded);
    ID3D12Resource_Release(results);
    ID3D12Resource_Release(single);
    ID3D12Resource_Release(ms);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(vs);
    free(ps);
    printf("d3d12 msaa: ok\n");
    return 0;
}
