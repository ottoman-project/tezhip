// Root constants, DrawInstanced, triangle strips and a float render target:
// a quad drawn as a strip of four vertices from SV_VertexID, its color from a pixel stage's CBV that
// the root signature binds as 32-bit constants (set whole, then one value changed), into an
// R32G32B32A32_FLOAT target read back through a footprint. Also CheckFeatureSupport's answers, and the real levels
// D3D12CreateDevice takes.
// Arguments: the vertex and pixel stages' DXBC (constants.vs.dxbc, constants.ps.dxbc).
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

// A DXBC container holding one RTS0 part: one root constants parameter, b0 space 0, 8 values,
// visible to the pixel stage. (Tezhip reads no checksum.)
static size_t root_signature(uint8_t *out) {
    uint8_t part[24 + 12 + 12];
    put(part + 0, 1);       // version 1.0
    put(part + 4, 1);       // one parameter
    put(part + 8, 24);      // parameters at 24
    put(part + 12, 0);      // no static samplers
    put(part + 16, 48);
    put(part + 20, 0);      // no flags
    put(part + 24, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS);
    put(part + 28, D3D12_SHADER_VISIBILITY_PIXEL);
    put(part + 32, 36);     // its constants at 36
    put(part + 36, 0);      // b0
    put(part + 40, 0);      // space 0
    put(part + 44, 8);      // 8 values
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

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    size_t vs_size = 0, ps_size = 0;
    void *vs = read_file(argv[1], &vs_size), *ps = read_file(argv[2], &ps_size);
    EXPECT(vs && ps);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    int metal = !target || !strcmp(target, "metal");

    // CheckFeatureSupport: shader model 6.6 at most on Metal (the requested one when lower) and 5.1
    // on host Vulkan, root signatures 1.1, binding tier 3 on Metal and 2 on host Vulkan, a float
    // format that renders, and the device's own feature level.
    /* Shader Model 6.6 on Metal, and on host Vulkan with waves of 32 lanes (NVIDIA's). */
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 waves = {0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS1, &waves, sizeof waves) == S_OK);
    EXPECT(!waves.WaveOps || (waves.WaveLaneCountMin == 32 && waves.WaveLaneCountMax == 32 && waves.Int64ShaderOps));
    const int six = metal || waves.WaveOps;
    D3D12_FEATURE_DATA_SHADER_MODEL model = {D3D_SHADER_MODEL_6_6};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_SHADER_MODEL, &model, sizeof model) == S_OK);
    EXPECT(model.HighestShaderModel == (six ? D3D_SHADER_MODEL_6_6 : D3D_SHADER_MODEL_5_1));
    model.HighestShaderModel = D3D_SHADER_MODEL_6_0;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_SHADER_MODEL, &model, sizeof model) == S_OK);
    EXPECT(model.HighestShaderModel == (six ? D3D_SHADER_MODEL_6_0 : D3D_SHADER_MODEL_5_1));
    D3D12_FEATURE_DATA_ROOT_SIGNATURE version = {D3D_ROOT_SIGNATURE_VERSION_1_1};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_ROOT_SIGNATURE, &version, sizeof version) == S_OK);
    EXPECT(version.HighestVersion == D3D_ROOT_SIGNATURE_VERSION_1_1);
    D3D12_FEATURE_DATA_D3D12_OPTIONS options;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof options) == S_OK);
    EXPECT(options.ResourceBindingTier == (metal ? D3D12_RESOURCE_BINDING_TIER_3 : D3D12_RESOURCE_BINDING_TIER_2));
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof options - 4) == E_INVALIDARG);
    D3D12_FEATURE_DATA_FORMAT_SUPPORT format = {DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_FORMAT_SUPPORT, &format, sizeof format) == S_OK);
    EXPECT(format.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET);
    D3D_FEATURE_LEVEL wanted[] = {D3D_FEATURE_LEVEL_12_2, TEZHIP_D3D12_FEATURE_LEVEL};
    D3D12_FEATURE_DATA_FEATURE_LEVELS levels = {2, wanted, 0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_FEATURE_LEVELS, &levels, sizeof levels) == S_OK);
    EXPECT(levels.MaxSupportedFeatureLevel == TEZHIP_D3D12_FEATURE_LEVEL);
    /* Real levels: 11_0 to 12_1 on Metal (12_0 and 12_1 only with tiled resources tier 2, there or on host Vulkan,
     * so the level reached is printed), 11_1 or 12_1 on host Vulkan where the options say so (NVIDIA's driver; MoltenVK has none); 12_2 nowhere. */
    D3D12_FEATURE_DATA_D3D12_OPTIONS tiers;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS, &tiers, sizeof tiers) == S_OK);
    const int eleven = metal || (tiers.OutputMergerLogicOp && tiers.TypedUAVLoadAdditionalFormats);
    const int twelve = tiers.TiledResourcesTier >= D3D12_TILED_RESOURCES_TIER_2;
    D3D_FEATURE_LEVEL real[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_12_1,
                                D3D_FEATURE_LEVEL_12_2};
    D3D12_FEATURE_DATA_FEATURE_LEVELS reals = {5, real, 0};
    HRESULT answered = ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_FEATURE_LEVELS, &reals, sizeof reals);
    EXPECT(eleven ? answered == S_OK && reals.MaxSupportedFeatureLevel == (twelve ? D3D_FEATURE_LEVEL_12_1 : D3D_FEATURE_LEVEL_11_1)
                 : answered == DXGI_ERROR_UNSUPPORTED);
    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, NULL) == (eleven ? S_FALSE : DXGI_ERROR_UNSUPPORTED));
    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_1, &IID_ID3D12Device, NULL) == (eleven ? S_FALSE : DXGI_ERROR_UNSUPPORTED));
    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_12_1, &IID_ID3D12Device, NULL) == (twelve ? S_FALSE : DXGI_ERROR_UNSUPPORTED));
    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_12_2, &IID_ID3D12Device, NULL) == DXGI_ERROR_UNSUPPORTED);

    // Without Windows' Graphics Tools there is no debug layer; and no experimental feature to turn on.
    void *debug = d;
    EXPECT(D3D12GetDebugInterface(&IID_ID3D12Debug, &debug) == DXGI_ERROR_SDK_COMPONENT_MISSING && !debug);
    EXPECT(D3D12EnableExperimentalFeatures(0, NULL, NULL, NULL) == S_OK);
    EXPECT(D3D12EnableExperimentalFeatures(1, &IID_ID3D12Device, NULL, NULL) == E_NOINTERFACE);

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
                                             .BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL,
                                             .SampleMask = UINT32_MAX,
                                             .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE,
                                                                 .DepthClipEnable = TRUE},
                                             .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
                                             .NumRenderTargets = 1,
                                             .RTVFormats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                             .SampleDesc = {1, 0}};
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);

    enum { W = 8, H = 4 };
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *rt = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&rt) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *rtvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    ID3D12Device_CreateRenderTargetView(d, rt, NULL, rtv);

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
    UINT64 total = 0;
    ID3D12Device_GetCopyableFootprints(d, &td, 0, 1, 0, &fp, NULL, NULL, &total);
    D3D12_HEAP_PROPERTIES readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = total, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *readback = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&readback) == S_OK);

    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    const float clear[4] = {0, 0, 0, 0};
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, clear, 0, NULL);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv, FALSE, NULL);
    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    // The color (0.25, 0.5, 0.75) and alpha 1.0's bits, then green changed alone.
    float one = 1.0f;
    uint32_t values[8] = {0};
    float color[4] = {0.25f, 0.5f, 0.75f, 0.0f};
    memcpy(values, color, sizeof color);
    memcpy(&values[4], &one, 4);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, values, 0);
    float green = 0.125f;
    uint32_t green_bits;
    memcpy(&green_bits, &green, 4);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstant(l, 0, green_bits, 1);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {rt, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                               D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = fp};
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = rt, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    const float expected[4] = {0.25f, 0.125f, 0.75f, 1.0f};
    for (unsigned y = 0; y < H; ++y)
        for (unsigned x = 0; x < W; ++x) {
            const float *texel = (const float *)(bytes + fp.Offset + y * fp.Footprint.RowPitch + x * 16);
            if (memcmp(texel, expected, 16)) {
                fprintf(stderr, "texel (%u,%u): %g %g %g %g\n", x, y, texel[0], texel[1], texel[2], texel[3]);
                return 1;
            }
        }
    ID3D12Resource_Unmap(readback, 0, NULL);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(rt);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(vs);
    free(ps);
    printf("root constants drawn; top feature level %#x, tiled resources tier %d\n", (unsigned)reals.MaxSupportedFeatureLevel,
           (int)tiers.TiledResourcesTier);
    return 0;
}
