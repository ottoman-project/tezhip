// Geometry, hull and domain stages (stages.hlsl) with root constants every stage reads, into a 64 by 64 target's quarters:
// - top left: points a geometry stage makes rectangles of;
// - top right: a patch of four points through hull and domain stages;
// - bottom left: the same patch with a geometry stage after them;
// - bottom right: nothing, the clear colour.
// Each stage writes a channel of its own, and only the last before the rasterizer may turn its position over (Vulkan's y
// points down), which the quarters show. A host without geometryShader (MoltenVK) refuses the pipelines.
// Argument: the fixtures' path before their entry points.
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
enum { SIDE = 64 };

static D3D12_SHADER_BYTECODE stage(const char *base, const char *entry) {
    char path[512];
    D3D12_SHADER_BYTECODE none = {NULL, 0};
    snprintf(path, sizeof path, "%s.%s.dxbc", base, entry);
    FILE *f = fopen(path, "rb");
    if (!f) return none;
    static uint8_t store[8][65536];
    static unsigned used;
    size_t size = fread(store[used], 1, sizeof store[0], f);
    fclose(f);
    D3D12_SHADER_BYTECODE code = {store[used++], size};
    return code;
}

int main(int argc, char **argv) {
    const char *base = argc > 1 ? argv[1] : "tests/d3d12/stages";
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);

    // Eight root constants at b0, visible to every stage.
    D3D12_ROOT_PARAMETER parameter = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, .Constants = {0, 0, 8},
                                      .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL};
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 1, .pParameters = &parameter};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob->lpVtbl->GetBufferPointer(blob), blob->lpVtbl->GetBufferSize(blob),
                                            &IID_ID3D12RootSignature, (void **)&root) == S_OK);

    D3D12_SHADER_BYTECODE vs = stage(base, "vs_main"), hs = stage(base, "hs_main"), ds = stage(base, "ds_main"),
                          point = stage(base, "gs_point"), triangle = stage(base, "gs_triangle"), ps = stage(base, "ps_main");
    EXPECT(vs.BytecodeLength && hs.BytecodeLength && ds.BytecodeLength && point.BytecodeLength && triangle.BytecodeLength && ps.BytecodeLength);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .VS = vs, .PS = ps, .SampleMask = 0xffffffff,
        .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE},
        .NumRenderTargets = 1, .RTVFormats = {DXGI_FORMAT_R8G8B8A8_UNORM}, .SampleDesc = {1, 0}};
    for (unsigned k = 0; k < 8; k++) pd.BlendState.RenderTarget[k].RenderTargetWriteMask = 15;
    ID3D12PipelineState *pipelines[3] = {NULL};
    HRESULT made[3];
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
    pd.GS = point;
    made[0] = ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipelines[0]);
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
    pd.HS = hs;
    pd.DS = ds;
    pd.GS = triangle;
    made[2] = ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipelines[2]);
    memset(&pd.GS, 0, sizeof pd.GS);
    made[1] = ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipelines[1]);
    printf("stages: pipelines %08x %08x %08x\n", (unsigned)made[0], (unsigned)made[1], (unsigned)made[2]);
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    int stages = 1;
#ifdef __APPLE__
    if (target && !strcmp(target, "vulkan")) stages = 0;
#else
    (void)target;
#endif
    for (unsigned k = 0; k < 3; k++) EXPECT(stages ? made[k] == S_OK : made[k] == DXGI_ERROR_UNSUPPORTED && !pipelines[k]);
    if (!stages) return 0;

    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT}, back = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIDE, .Height = SIDE, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = SIDE * 256, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *image = NULL, *readback = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&image) == S_OK);
    EXPECT(ID3D12Device_CreateCommittedResource(d, &back, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&readback) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *views = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&views) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(views);
    ID3D12Device_CreateRenderTargetView(d, image, NULL, rtv);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    const float clear[4] = {1, 1, 1, 1};
    D3D12_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    D3D12_RECT scissor = {0, 0, SIDE, SIDE};
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, clear, 0, NULL);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv, FALSE, NULL);
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    // Clip space's rectangles: y points up.
    const float constants[3][8] = {{-1, 1, 0, 0, 0.2f, 0.4f, 0.6f, 0.8f}, {0, 1, 1, 0, 0.2f, 0.4f, 0.6f, 0.8f}, {-1, 0, 0, -1, 0.2f, 0.4f, 0.6f, 0.8f}};
    for (unsigned k = 0; k < 3; k++) {
        ID3D12GraphicsCommandList_SetPipelineState(l, pipelines[k]);
        ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, constants[k], 0);
        ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, k ? D3D_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST : D3D_PRIMITIVE_TOPOLOGY_POINTLIST);
        ID3D12GraphicsCommandList_DrawInstanced(l, k ? 4 : 1, 1, 0, 0);
    }
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {image, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                               D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = image, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                      .PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, SIDE, SIDE, 1, 256}}};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[1] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == S_OK);

    const uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    // Red 51 from the vertex stage, green 102 the hull's, blue 153 the domain's, alpha 204 the geometry's.
    const uint32_t expected[4] = {0xcc000033, 0x00996633, 0xcc996633, 0xffffffff};
    unsigned wrong = 0;
    for (unsigned y = 0; y < SIDE; y++)
        for (unsigned x = 0; x < SIDE; x++) {
            uint32_t pixel;
            memcpy(&pixel, bytes + y * 256 + x * 4, 4);
            unsigned quarter = (x >= SIDE / 2) | (y >= SIDE / 2) << 1;
            if (pixel != expected[quarter] && wrong++ < 4) fprintf(stderr, "(%u, %u): %08x, expected %08x\n", x, y, pixel, expected[quarter]);
        }
    EXPECT(!wrong);
    printf("stages: three quarters drawn\n");
    return 0;
}
