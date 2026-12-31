// Direct3D 12 pipelines' newer parts and queues' descriptions, on Metal and host Vulkan:
// - queues of HIGH priority and of no GPU timeout are made and say so; GLOBAL_REALTIME and unknown flags are refused;
// - pipelines' cached blobs and libraries: a stored pipeline loads by its name and description alone, also from the library
//   serialized and opened again; other descriptions, names it has not, names it has already and damaged blobs are refused;
// - depth bounds: fragments are kept where the depth stored is within them, in one pass with a pipeline without them, and none are
//   where the least is past the most;
// - barycentrics: equal to attributes that are each corner's own, perspective-correct and linear, and flat inputs read at each
//   corner (host Vulkan; Metal refuses those, and reports no barycentrics for it).
// Argument: the path of the .dxil files up to their stages (pipelines_dxil.py).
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

enum { SIDE = 32 };
#define VERSION_MISMATCH ((HRESULT)0x887e0002)
#define ADAPTER_NOT_FOUND ((HRESULT)0x887e0001)

static D3D12_SHADER_BYTECODE load(const char *prefix, const char *stage) {
    char path[512];
    snprintf(path, sizeof path, "%s.%s.dxil", prefix, stage);
    D3D12_SHADER_BYTECODE code = {NULL, 0};
    FILE *f = fopen(path, "rb");
    if (!f) return code;
    fseek(f, 0, SEEK_END);
    code.BytecodeLength = (SIZE_T)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *data = malloc(code.BytecodeLength);
    if (data && fread(data, 1, code.BytecodeLength, f) == code.BytecodeLength) code.pShaderBytecode = data;
    fclose(f);
    return code;
}

static ID3D12Device *d;
static ID3D12Device2 *d2;
static ID3D12CommandQueue *q;
static ID3D12Fence *f;
static ID3D12CommandAllocator *a;
static ID3D12Resource *image, *depth, *readback;
static D3D12_CPU_DESCRIPTOR_HANDLE rtv, dsv;
static ID3D12RootSignature *root;
static UINT64 fenced;

#define SUBOBJECT(T) struct { _Alignas(void *) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type; T desc; }

typedef struct {
    SUBOBJECT(ID3D12RootSignature *) root;
    SUBOBJECT(D3D12_SHADER_BYTECODE) vs;
    SUBOBJECT(D3D12_SHADER_BYTECODE) ps;
    SUBOBJECT(D3D12_BLEND_DESC) blend;
    SUBOBJECT(D3D12_RASTERIZER_DESC) raster;
    SUBOBJECT(D3D12_DEPTH_STENCIL_DESC1) depth;
    SUBOBJECT(D3D12_PRIMITIVE_TOPOLOGY_TYPE) topology;
    SUBOBJECT(struct D3D12_RT_FORMAT_ARRAY) targets;
    SUBOBJECT(DXGI_FORMAT) dsv;
} Stream;

static Stream describe(D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE ps, BOOL bounds) {
    Stream s;
    memset(&s, 0, sizeof s);
    s.root.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE;
    s.root.desc = root;
    s.vs.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS;
    s.vs.desc = vs;
    s.ps.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS;
    s.ps.desc = ps;
    s.blend.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND;
    // Added to what is there: each draw has a channel of its own.
    s.blend.desc.RenderTarget[0] = (D3D12_RENDER_TARGET_BLEND_DESC){
        .BlendEnable = TRUE, .SrcBlend = D3D12_BLEND_ONE, .DestBlend = D3D12_BLEND_ONE, .BlendOp = D3D12_BLEND_OP_ADD,
        .SrcBlendAlpha = D3D12_BLEND_ONE, .DestBlendAlpha = D3D12_BLEND_ONE, .BlendOpAlpha = D3D12_BLEND_OP_ADD,
        .RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL};
    s.raster.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER;
    s.raster.desc = (D3D12_RASTERIZER_DESC){.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE};
    s.depth.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL1;
    s.depth.desc.DepthBoundsTestEnable = bounds;
    s.topology.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY;
    s.topology.desc = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    s.targets.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS;
    s.targets.desc.NumRenderTargets = 1;
    s.targets.desc.RTFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    s.dsv.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT;
    s.dsv.desc = DXGI_FORMAT_D32_FLOAT;
    return s;
}

static HRESULT make(Stream *s, ID3D12PipelineState **out) {
    D3D12_PIPELINE_STATE_STREAM_DESC desc = {sizeof *s, s};
    *out = NULL;
    return ID3D12Device2_CreatePipelineState(d2, &desc, &IID_ID3D12PipelineState, (void **)out);
}

static int queues(void) {
    D3D12_FEATURE_DATA_COMMAND_QUEUE_PRIORITY data = {D3D12_COMMAND_LIST_TYPE_DIRECT, D3D12_COMMAND_QUEUE_PRIORITY_HIGH, FALSE};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_COMMAND_QUEUE_PRIORITY, &data, sizeof data) == S_OK);
    EXPECT(data.PriorityForTypeIsSupported);
    data.Priority = D3D12_COMMAND_QUEUE_PRIORITY_GLOBAL_REALTIME;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_COMMAND_QUEUE_PRIORITY, &data, sizeof data) == S_OK);
    EXPECT(!data.PriorityForTypeIsSupported);
    ID3D12CommandQueue *made = NULL;
    D3D12_COMMAND_QUEUE_DESC desc = {D3D12_COMMAND_LIST_TYPE_COMPUTE, D3D12_COMMAND_QUEUE_PRIORITY_HIGH,
                                     D3D12_COMMAND_QUEUE_FLAG_DISABLE_GPU_TIMEOUT, 0};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &desc, &IID_ID3D12CommandQueue, (void **)&made) == S_OK);
    D3D12_COMMAND_QUEUE_DESC got = ID3D12CommandQueue_GetDesc(made);
    EXPECT(got.Priority == D3D12_COMMAND_QUEUE_PRIORITY_HIGH && got.Flags == D3D12_COMMAND_QUEUE_FLAG_DISABLE_GPU_TIMEOUT && got.NodeMask == 1);
    ID3D12CommandQueue_Release(made);
    desc.Flags = (D3D12_COMMAND_QUEUE_FLAGS)8;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &desc, &IID_ID3D12CommandQueue, (void **)&made) == E_INVALIDARG);
    desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_GLOBAL_REALTIME;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &desc, &IID_ID3D12CommandQueue, (void **)&made) == E_INVALIDARG);
    return 0;
}

static int libraries(D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE ps, D3D12_SHADER_BYTECODE cs) {
    static const WCHAR first[] = {'f', 'i', 'r', 's', 't', 0}, second[] = {'s', 'e', 'c', 'o', 'n', 'd', '!', 0}, third[] = {'t', 0},
                       fourth[] = {'u', 0};
    D3D12_FEATURE_DATA_SHADER_CACHE cache = {0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_SHADER_CACHE, &cache, sizeof cache) == S_OK);
    EXPECT(cache.SupportFlags == (D3D12_SHADER_CACHE_SUPPORT_SINGLE_PSO | D3D12_SHADER_CACHE_SUPPORT_LIBRARY));
    ID3D12PipelineLibrary1 *library = NULL, *again = NULL;
    EXPECT(ID3D12Device2_CreatePipelineLibrary(d2, NULL, 0, &IID_ID3D12PipelineLibrary1, (void **)&library) == S_OK);
    const SIZE_T empty = ID3D12PipelineLibrary1_GetSerializedSize(library);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC gd = {.pRootSignature = root, .VS = vs, .PS = ps, .SampleMask = UINT32_MAX,
        .BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL,
        .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE},
        .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, .NumRenderTargets = 1,
        .RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}};
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {.pRootSignature = root, .CS = cs};
    ID3D12PipelineState *graphics = NULL, *compute = NULL, *streamed = NULL, *got = NULL;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &gd, &IID_ID3D12PipelineState, (void **)&graphics) == S_OK);
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &cd, &IID_ID3D12PipelineState, (void **)&compute) == S_OK);
    Stream stream = describe(vs, ps, FALSE);
    EXPECT(make(&stream, &streamed) == S_OK);
    EXPECT(ID3D12PipelineLibrary1_StorePipeline(library, first, graphics) == S_OK);
    EXPECT(ID3D12PipelineLibrary1_StorePipeline(library, first, compute) == E_INVALIDARG);
    EXPECT(ID3D12PipelineLibrary1_StorePipeline(library, second, compute) == S_OK);
    EXPECT(ID3D12PipelineLibrary1_StorePipeline(library, third, streamed) == S_OK);
    const SIZE_T size = ID3D12PipelineLibrary1_GetSerializedSize(library);
    EXPECT(size > empty);
    uint8_t *bytes = malloc(size);
    EXPECT(ID3D12PipelineLibrary1_Serialize(library, bytes, size - 1) == E_INVALIDARG);
    EXPECT(ID3D12PipelineLibrary1_Serialize(library, bytes, size) == S_OK);
    EXPECT(ID3D12Device2_CreatePipelineLibrary(d2, bytes, size, &IID_ID3D12PipelineLibrary1, (void **)&again) == S_OK);
    EXPECT(ID3D12PipelineLibrary1_GetSerializedSize(again) == size);
    // Damaged, cut short, of another version and of another adapter.
    ID3D12PipelineLibrary *none = NULL;
    bytes[40] ^= 1;
    EXPECT(ID3D12Device2_CreatePipelineLibrary(d2, bytes, size, &IID_ID3D12PipelineLibrary, (void **)&none) == E_INVALIDARG && !none);
    bytes[40] ^= 1;
    EXPECT(ID3D12Device2_CreatePipelineLibrary(d2, bytes, size - 4, &IID_ID3D12PipelineLibrary, (void **)&none) == E_INVALIDARG);
    bytes[4] ^= 2;
    EXPECT(ID3D12Device2_CreatePipelineLibrary(d2, bytes, size, &IID_ID3D12PipelineLibrary, (void **)&none) == VERSION_MISMATCH);
    bytes[4] ^= 2;
    bytes[20] ^= 1;
    EXPECT(ID3D12Device2_CreatePipelineLibrary(d2, bytes, size, &IID_ID3D12PipelineLibrary, (void **)&none) == ADAPTER_NOT_FOUND);
    free(bytes);
    D3D12_PIPELINE_STATE_STREAM_DESC sd = {sizeof stream, &stream};
    for (int k = 0; k < 2; k++) {
        ID3D12PipelineLibrary1 *l = k ? again : library;
        // Twice: made, then kept.
        for (int n = 0; n < 2; n++) {
            EXPECT(ID3D12PipelineLibrary1_LoadGraphicsPipeline(l, first, &gd, &IID_ID3D12PipelineState, (void **)&got) == S_OK && got);
            ID3D12PipelineState_Release(got);
            EXPECT(ID3D12PipelineLibrary1_LoadComputePipeline(l, second, &cd, &IID_ID3D12PipelineState, (void **)&got) == S_OK && got);
            ID3D12PipelineState_Release(got);
            EXPECT(ID3D12PipelineLibrary1_LoadPipeline(l, third, &sd, &IID_ID3D12PipelineState, (void **)&got) == S_OK && got);
            ID3D12PipelineState_Release(got);
        }
        EXPECT(ID3D12PipelineLibrary1_LoadGraphicsPipeline(l, fourth, &gd, &IID_ID3D12PipelineState, (void **)&got) == E_INVALIDARG && !got);
        EXPECT(ID3D12PipelineLibrary1_LoadGraphicsPipeline(l, second, &gd, &IID_ID3D12PipelineState, (void **)&got) == E_INVALIDARG);
        D3D12_GRAPHICS_PIPELINE_STATE_DESC other = gd;
        other.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
        EXPECT(ID3D12PipelineLibrary1_LoadGraphicsPipeline(l, first, &other, &IID_ID3D12PipelineState, (void **)&got) == E_INVALIDARG);
    }
    // A cached blob comes back with its own description alone.
    ID3DBlob *blob = NULL, *compute_blob = NULL;
    EXPECT(ID3D12PipelineState_GetCachedBlob(graphics, &blob) == S_OK && blob);
    EXPECT(ID3D12PipelineState_GetCachedBlob(compute, &compute_blob) == S_OK && compute_blob);
    gd.CachedPSO = (D3D12_CACHED_PIPELINE_STATE){ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob)};
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &gd, &IID_ID3D12PipelineState, (void **)&got) == S_OK);
    ID3D12PipelineState_Release(got);
    cd.CachedPSO = gd.CachedPSO;
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &cd, &IID_ID3D12PipelineState, (void **)&got) == E_INVALIDARG);
    cd.CachedPSO = (D3D12_CACHED_PIPELINE_STATE){ID3D10Blob_GetBufferPointer(compute_blob), ID3D10Blob_GetBufferSize(compute_blob)};
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &cd, &IID_ID3D12PipelineState, (void **)&got) == S_OK);
    ID3D12PipelineState_Release(got);
    ID3D10Blob_Release(blob);
    ID3D10Blob_Release(compute_blob);
    ID3D12PipelineLibrary1_Release(library);
    ID3D12PipelineLibrary1_Release(again);
    ID3D12PipelineState_Release(graphics);
    ID3D12PipelineState_Release(compute);
    ID3D12PipelineState_Release(streamed);
    return 0;
}

static int begin(ID3D12GraphicsCommandList1 **out) {
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
    ID3D12GraphicsCommandList1 *l = NULL;
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, a, NULL, &IID_ID3D12GraphicsCommandList1, (void **)&l) == S_OK);
    const float none[4] = {0, 0, 0, 0};
    const D3D12_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    const D3D12_RECT all = {0, 0, SIDE, SIDE}, right = {SIDE / 2, 0, SIDE, SIDE};
    ID3D12GraphicsCommandList1_ClearRenderTargetView(l, rtv, none, 0, NULL);
    ID3D12GraphicsCommandList1_ClearDepthStencilView(l, dsv, D3D12_CLEAR_FLAG_DEPTH, 0.25f, 0, 0, NULL);
    ID3D12GraphicsCommandList1_ClearDepthStencilView(l, dsv, D3D12_CLEAR_FLAG_DEPTH, 0.75f, 0, 1, &right);
    ID3D12GraphicsCommandList1_OMSetRenderTargets(l, 1, &rtv, FALSE, &dsv);
    ID3D12GraphicsCommandList1_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList1_RSSetScissorRects(l, 1, &all);
    ID3D12GraphicsCommandList1_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList1_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    *out = l;
    return 0;
}

static void draw(ID3D12GraphicsCommandList1 *l, ID3D12PipelineState *p, int channel) {
    float color[4] = {0, 0, 0, 0};
    color[channel] = 1;
    ID3D12GraphicsCommandList1_SetPipelineState(l, p);
    ID3D12GraphicsCommandList1_SetGraphicsRoot32BitConstants(l, 0, 4, color, 0);
    ID3D12GraphicsCommandList1_DrawInstanced(l, 3, 1, 0, 0);
}

static int finish(ID3D12GraphicsCommandList1 *l, uint8_t pixels[SIDE][SIDE][4]) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {image, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                               D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList1_ResourceBarrier(l, 1, &b);
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = image, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                      .PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, SIDE, SIDE, 1, 256}}};
    ID3D12GraphicsCommandList1_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    ID3D12GraphicsCommandList1_ResourceBarrier(l, 1, &b);
    EXPECT(ID3D12GraphicsCommandList1_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, ++fenced) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, fenced, NULL) == S_OK);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == S_OK);
    ID3D12GraphicsCommandList1_Release(l);
    const uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    for (int y = 0; y < SIDE; y++) memcpy(pixels[y], bytes + 256 * y, 4 * SIDE);
    ID3D12Resource_Unmap(readback, 0, NULL);
    return 0;
}

static int bounds(D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE ps, int *tested) {
    D3D12_FEATURE_DATA_D3D12_OPTIONS2 options = {0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS2, &options, sizeof options) == S_OK);
    ID3D12PipelineState *within = NULL, *plain = NULL;
    Stream s = describe(vs, ps, TRUE);
    HRESULT made = make(&s, &within);
    *tested = options.DepthBoundsTestSupported;
    if (!*tested) { EXPECT(made == DXGI_ERROR_UNSUPPORTED); return 0; }
    EXPECT(made == S_OK);
    s = describe(vs, ps, FALSE);
    EXPECT(make(&s, &plain) == S_OK);
    static uint8_t pixels[SIDE][SIDE][4];
    ID3D12GraphicsCommandList1 *l = NULL;
    // The halves hold 0.25 and 0.75, and every fragment's own depth is 0.5.
    EXPECT(!begin(&l));
    ID3D12GraphicsCommandList1_OMSetDepthBounds(l, 0.5f, 1);
    draw(l, within, 0);
    draw(l, plain, 2);
    ID3D12GraphicsCommandList1_OMSetDepthBounds(l, 0.1f, 0.3f);
    draw(l, within, 1);
    ID3D12GraphicsCommandList1_OMSetDepthBounds(l, 0.8f, 0.2f);
    draw(l, within, 3);
    EXPECT(!finish(l, pixels));
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            const uint8_t *p = pixels[y][x];
            const int right = x >= SIDE / 2;
            if (p[0] != (right ? 255 : 0) || p[1] != (right ? 0 : 255) || p[2] != 255 || p[3] != 0) {
                fprintf(stderr, "bounds: (%d, %d) is %d %d %d %d\n", x, y, p[0], p[1], p[2], p[3]);
                return 1;
            }
        }
    // A new list's bounds are 0 and 1; and the last pass's do not reach a pipeline without them in the next.
    EXPECT(!begin(&l));
    draw(l, plain, 0);
    draw(l, within, 1);
    EXPECT(!finish(l, pixels));
    for (int y = 0; y < SIDE; y++) for (int x = 0; x < SIDE; x++) EXPECT(pixels[y][x][0] == 255 && pixels[y][x][1] == 255);
    ID3D12PipelineState_Release(within);
    ID3D12PipelineState_Release(plain);
    return 0;
}

static int barycentrics(D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE bary, D3D12_SHADER_BYTECODE corner, int metal, int *reported) {
    D3D12_FEATURE_DATA_D3D12_OPTIONS3 options = {0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS3, &options, sizeof options) == S_OK);
    *reported = options.BarycentricsSupported;
    if (!metal && !*reported) return 0;
    EXPECT(!metal || !*reported);
    static uint8_t pixels[SIDE][SIDE][4];
    ID3D12GraphicsCommandList1 *l = NULL;
    ID3D12PipelineState *p = NULL;
    Stream s = describe(vs, bary, FALSE);
    EXPECT(make(&s, &p) == S_OK);
    EXPECT(!begin(&l));
    draw(l, p, 0);
    EXPECT(!finish(l, pixels));
    int least = 255, most = 0;
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            const uint8_t *t = pixels[y][x];
            if (t[0] > 1 || t[1] > 1 || t[3] != 255) {
                fprintf(stderr, "barycentrics: (%d, %d) is %d %d %d %d\n", x, y, t[0], t[1], t[2], t[3]);
                return 1;
            }
            if (t[2] < least) least = t[2];
            if (t[2] > most) most = t[2];
        }
    // The second corner's is most in the last pixel: 0.4922 / 2 of 0.0156 + 0.4922 / 2 + 0.4922 / 4, 0.64 (163).
    if (!(least < 8 && most > 160 && most < 166)) { fprintf(stderr, "barycentrics: %d to %d\n", least, most); return 1; }
    ID3D12PipelineState_Release(p);
    s = describe(vs, corner, FALSE);
    HRESULT made = make(&s, &p);
    if (metal) { EXPECT(made != S_OK && !p); return 0; }
    EXPECT(made == S_OK);
    EXPECT(!begin(&l));
    draw(l, p, 0);
    EXPECT(!finish(l, pixels));
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            const uint8_t *t = pixels[y][x];
            if (t[0] != 10 || t[1] != 40 || t[2] != 70 || t[3] != 10) {
                fprintf(stderr, "corners: (%d, %d) is %d %d %d %d\n", x, y, t[0], t[1], t[2], t[3]);
                return 1;
            }
        }
    ID3D12PipelineState_Release(p);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    static const char *stages[5] = {"vs_main", "ps_color", "ps_bary", "ps_corner", "cs_none"};
    D3D12_SHADER_BYTECODE codes[5];
    for (int k = 0; k < 5; k++) EXPECT((codes[k] = load(argv[1], stages[k])).pShaderBytecode);
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    const int metal = !target || !strcmp(target, "metal");
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device2, (void **)&d2) == S_OK);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT, .Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    D3D12_ROOT_PARAMETER parameter = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, .Constants = {0, 0, 4}};
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 1, .pParameters = &parameter};
    ID3DBlob *blob = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                            &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    ID3D10Blob_Release(blob);
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT}, back = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIDE, .Height = SIDE, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&image) == S_OK);
    td.Format = DXGI_FORMAT_D32_FLOAT;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_DEPTH_WRITE, NULL,
                                                &IID_ID3D12Resource, (void **)&depth) == S_OK);
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 256 * SIDE, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    EXPECT(ID3D12Device_CreateCommittedResource(d, &back, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&readback) == S_OK);
    ID3D12DescriptorHeap *heaps[2] = {NULL, NULL};
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heaps[0]) == S_OK);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heaps[1]) == S_OK);
    rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heaps[0]);
    dsv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heaps[1]);
    ID3D12Device_CreateRenderTargetView(d, image, NULL, rtv);
    ID3D12Device_CreateDepthStencilView(d, depth, NULL, dsv);

    int tested = 0, reported = 0;
    if (queues() || libraries(codes[0], codes[1], codes[4]) || bounds(codes[0], codes[1], &tested) ||
        barycentrics(codes[0], codes[2], codes[3], metal, &reported)) return 1;

    for (int k = 0; k < 2; k++) ID3D12DescriptorHeap_Release(heaps[k]);
    ID3D12Resource_Release(image);
    ID3D12Resource_Release(depth);
    ID3D12Resource_Release(readback);
    ID3D12RootSignature_Release(root);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12Device2_Release(d2);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("pipelines: ok (depth bounds %s, barycentrics %s)\n", tested ? "drawn" : "none", reported ? "and corners" : metal ? "alone" : "none");
    return 0;
}
