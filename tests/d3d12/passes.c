// Direct3D's passes joined on Metal and clears folded on host Vulkan: clears that the next pass makes as it loads, and passes that go on
// from one command list to the next. Each case draws over 128 x 128 targets and reads them back, with what joining wrongly
// would change: clears in order, over parts and other views of what is drawn, of depth and stencil apart, and of targets the
// next pass does not have; lists whose state must not reach the next one; and writes a barrier orders between two lists.
// Argument: the directory of passes.*.dxbc (tests/d3d12/passes.sh).
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EXPECT(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
// Wide enough that a tile GPU shades the target in parts (the words' order below).
enum { SIDE = 128, PITCH = 4 * SIDE, LISTS = 4 };
// Two colors, a depth-stencil, a color array and typeless and typed sRGB targets.
enum { A, B, DEPTH, ARRAY, TYPELESS, SRGB, RESOURCES };
enum { RTV_A, RTV_B, RTV_LAYER0, RTV_LAYER1, RTV_LAYERS, RTV_UNORM, RTV_SRGB, RTV_LINEAR_ON_SRGB, RTV_SRGB_ON_A, RTVS };
enum { FLAT, FLAT_TWO, BIASED, LINES, WRITE, READ, STENCIL, PIPELINES };
#define RED 0xff0000ffu
#define GREEN 0xff00ff00u
#define BLUE 0xffff0000u

static ID3D12Device *d;
static ID3D12CommandQueue *q;
static ID3D12Fence *f;
static UINT64 fenced;
static ID3D12RootSignature *root;
static ID3D12PipelineState *pipelines[PIPELINES];
static ID3D12CommandAllocator *allocators[LISTS];
static ID3D12GraphicsCommandList *lists[LISTS], *l;
static int open_lists, wrong;
static ID3D12Resource *resources[RESOURCES], *words, *readback;
static D3D12_CPU_DESCRIPTOR_HANDLE rtvs[RTVS], dsv;
static const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 1}, half[4] = {0.5f, 0.5f, 0.5f, 1};

static void *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof path, "%s/passes.%s.dxbc", directory, name);
    FILE *file = fopen(path, "rb");
    EXPECT(file);
    void *data = malloc(65536);
    *size = fread(data, 1, 65536, file);
    fclose(file);
    return data;
}

// The next command list of the case, which `l` records.
static void next(void) {
    EXPECT(open_lists < LISTS);
    l = lists[open_lists];
    EXPECT(ID3D12CommandAllocator_Reset(allocators[open_lists]) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(l, allocators[open_lists++], NULL) == S_OK);
}
static void run(int again) {
    ID3D12CommandList *all[LISTS];
    for (int k = 0; k < open_lists; k++) {
        EXPECT(ID3D12GraphicsCommandList_Close(lists[k]) == S_OK);
        all[k] = (ID3D12CommandList *)lists[k];
    }
    for (int k = 0; k <= again; k++) {
        ID3D12CommandQueue_ExecuteCommandLists(q, open_lists, all);
        EXPECT(ID3D12CommandQueue_Signal(q, f, ++fenced) == S_OK);
        EXPECT(ID3D12Fence_SetEventOnCompletion(f, fenced, NULL) == S_OK);
    }
    open_lists = 0;
}
static void barrier(ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}
static void order_words(void) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV, .UAV = {words}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}
static void clear(int view, const float *color) { ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtvs[view], color, 0, NULL); }
static void clear_depth(D3D12_CLEAR_FLAGS flags, float depth, int stencil) {
    ID3D12GraphicsCommandList_ClearDepthStencilView(l, dsv, flags, depth, (UINT8)stencil, 0, NULL);
}
static void targets(int count, int first, int second, int depth) {
    D3D12_CPU_DESCRIPTOR_HANDLE views[2] = {rtvs[first], rtvs[second]};
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, count, views, FALSE, depth ? &dsv : NULL);
}
// Draws `color` at `depth` over columns `left` to `right`, eighths of the target.
static void draw(int pipeline, const float *color, float depth, int left, int right) {
    const D3D12_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    const D3D12_RECT scissor = {left * SIDE / 8, 0, right * SIDE / 8, SIDE};
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_SetPipelineState(l, pipelines[pipeline]);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_OMSetStencilRef(l, 3);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 4, color, 0);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 1, &depth, 4);
    ID3D12GraphicsCommandList_SetGraphicsRootUnorderedAccessView(l, 1, ID3D12Resource_GetGPUVirtualAddress(words));
    ID3D12GraphicsCommandList_DrawInstanced(l, 3, 1, 0, 0);
}
// Layer `layer` of a target holds `left` in its left half and `right` in the rest.
static void check(const char *name, int resource, int layer, uint32_t left, uint32_t right) {
    next();
    barrier(resources[resource], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION from = {resources[resource], D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = layer}};
    DXGI_FORMAT format = resource == TYPELESS ? DXGI_FORMAT_R8G8B8A8_TYPELESS :
                         resource == SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    D3D12_TEXTURE_COPY_LOCATION to = {readback, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                      {.PlacedFootprint = {0, {format, SIDE, SIDE, 1, PITCH}}}};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    barrier(resources[resource], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    run(0);
    const uint8_t *data;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&data) == S_OK);
    for (int k = 0; k < SIDE * SIDE; k++) {
        const uint32_t expected = k % SIDE < SIDE / 2 ? left : right;
        uint32_t got;
        memcpy(&got, data + PITCH * (k / SIDE) + 4 * (k % SIDE), 4);
        if (got != expected) {
            fprintf(stderr, "%s: pixel %d, %d is %08x, not %08x\n", name, k % SIDE, k / SIDE, got, expected);
            wrong++;
            break;
        }
    }
    ID3D12Resource_Unmap(readback, 0, NULL);
}

static ID3D12Resource *texture(DXGI_FORMAT format, int layers, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIDE, .Height = SIDE, .DepthOrArraySize = (UINT16)layers,
                                .MipLevels = 1, .Format = format, .SampleDesc = {1, 0}, .Flags = flags};
    ID3D12Resource *made = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&made) == S_OK);
    return made;
}
static ID3D12Resource *buffer(D3D12_HEAP_TYPE type, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = PITCH * SIDE, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
                                .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = flags};
    ID3D12Resource *made = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&made) == S_OK);
    return made;
}

static void setup(const char *directory) {
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    EXPECT(D3D12CreateDevice(NULL, !target || !strcmp(target, "metal") ? D3D_FEATURE_LEVEL_11_0 : TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device,
                             (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC queue = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &queue, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    D3D12_ROOT_PARAMETER parameters[2] = {
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, .Constants = {0, 0, 5}},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV, .Descriptor = {2, 0}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL}};
    D3D12_ROOT_SIGNATURE_DESC desc = {.NumParameters = 2, .pParameters = parameters};
    ID3DBlob *blob = NULL;
    EXPECT(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature,
                                            (void **)&root) == S_OK);
    size_t vs_size, sizes[3];
    void *vs = load(directory, "vs_main", &vs_size);
    void *stages[3] = {load(directory, "ps_flat", &sizes[0]), load(directory, "ps_write", &sizes[1]), load(directory, "ps_read", &sizes[2])};
    for (int k = 0; k < PIPELINES; k++) {
        const int stage = k == WRITE ? 1 : k == READ ? 2 : 0;
        const int depth = k == FLAT_TWO || k == BIASED || k == STENCIL;
        D3D12_DEPTH_STENCILOP_DESC face = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_EQUAL};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {
            .pRootSignature = root, .VS = {vs, vs_size}, .PS = {stages[stage], sizes[stage]}, .SampleMask = UINT32_MAX,
            .RasterizerState = {.FillMode = k == LINES ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE,
                                .DepthBias = k == BIASED ? -(1 << 23) : 0, .DepthClipEnable = TRUE},
            .DepthStencilState = {.DepthEnable = depth, .DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO, .DepthFunc = D3D12_COMPARISON_FUNC_LESS,
                                  .StencilEnable = k == STENCIL, .StencilReadMask = 0xff, .FrontFace = face, .BackFace = face},
            .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, .NumRenderTargets = k == FLAT_TWO ? 2 : 1,
            .RTVFormats = {DXGI_FORMAT_R8G8B8A8_UNORM, k == FLAT_TWO ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_UNKNOWN},
            .DSVFormat = depth ? DXGI_FORMAT_D32_FLOAT_S8X24_UINT : DXGI_FORMAT_UNKNOWN, .SampleDesc = {1, 0}};
        for (int i = 0; i < 2; i++) pd.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipelines[k]) == S_OK);
    }
    const D3D12_RESOURCE_FLAGS renders = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    resources[A] = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, renders, D3D12_RESOURCE_STATE_RENDER_TARGET);
    resources[B] = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, renders, D3D12_RESOURCE_STATE_RENDER_TARGET);
    resources[ARRAY] = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 2, renders, D3D12_RESOURCE_STATE_RENDER_TARGET);
    resources[TYPELESS] = texture(DXGI_FORMAT_R8G8B8A8_TYPELESS, 1, renders, D3D12_RESOURCE_STATE_RENDER_TARGET);
    resources[SRGB] = texture(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 1, renders, D3D12_RESOURCE_STATE_RENDER_TARGET);
    resources[DEPTH] = texture(DXGI_FORMAT_D32_FLOAT_S8X24_UINT, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    words = buffer(D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    readback = buffer(D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_DESCRIPTOR_HEAP_DESC rtv_heap = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = RTVS};
    D3D12_DESCRIPTOR_HEAP_DESC dsv_heap = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *heaps[2];
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &rtv_heap, &IID_ID3D12DescriptorHeap, (void **)&heaps[0]) == S_OK);
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &dsv_heap, &IID_ID3D12DescriptorHeap, (void **)&heaps[1]) == S_OK);
    static const struct { int resource; DXGI_FORMAT format; int first, count; } views[RTVS] = {
        {A, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0}, {B, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0}, {ARRAY, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 1},
        {ARRAY, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1}, {ARRAY, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 2}, {TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0},
        {TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 0, 0}, {SRGB, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 0},
        {A, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 0, 0}};
    for (int k = 0; k < RTVS; k++) {
        rtvs[k] = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heaps[0]);
        rtvs[k].ptr += k * ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_RENDER_TARGET_VIEW_DESC view = {.Format = views[k].format, .ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D};
        if (views[k].count) {
            view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray.FirstArraySlice = views[k].first;
            view.Texture2DArray.ArraySize = views[k].count;
        }
        ID3D12Device_CreateRenderTargetView(d, resources[views[k].resource], &view, rtvs[k]);
    }
    dsv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heaps[1]);
    ID3D12Device_CreateDepthStencilView(d, resources[DEPTH], NULL, dsv);
    for (int k = 0; k < LISTS; k++) {
        EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocators[k]) == S_OK);
        EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[k], NULL, &IID_ID3D12GraphicsCommandList,
                                              (void **)&lists[k]) == S_OK);
        EXPECT(ID3D12GraphicsCommandList_Close(lists[k]) == S_OK);
    }
}

int main(int argc, char **argv) {
    setup(argc > 1 ? argv[1] : "tests/d3d12");
    const D3D12_CLEAR_FLAGS whole = D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL;

    // The usual frame: two colors and depth cleared, then drawn. Twice, as lists may be: the clears stay in them.
    next();
    clear(RTV_A, red), clear(RTV_B, blue), clear_depth(whole, 0.5f, 3);
    targets(2, RTV_A, RTV_B, 1), draw(FLAT_TWO, green, 0.25f, 0, 4), draw(FLAT_TWO, green, 0.75f, 4, 8);
    run(1);
    check("frame", A, 0, GREEN, RED), check("frame", B, 0, GREEN, BLUE);

    // The same with the clears in a list of their own, a barrier list, and the pass over two lists.
    next();
    clear(RTV_A, red), clear(RTV_B, blue), clear_depth(whole, 0.5f, 3);
    next(), order_words();
    next(), targets(2, RTV_A, RTV_B, 1), draw(FLAT_TWO, blue, 0.75f, 0, 8);
    next(), targets(2, RTV_A, RTV_B, 1), draw(FLAT_TWO, green, 0.25f, 0, 4);
    run(1);
    check("lists", A, 0, GREEN, RED), check("lists", B, 0, GREEN, BLUE);

    // The last clear stands, and a target the pass lacks is cleared too.
    next();
    clear(RTV_A, green), clear(RTV_B, red), clear(RTV_A, blue);
    targets(1, RTV_A, 0, 0), draw(FLAT, green, 0, 0, 4);
    run(0);
    check("clears in order", A, 0, GREEN, BLUE), check("other target", B, 0, RED, RED);

    // Clears nothing follows, and one with draws within its own pass.
    next(), clear(RTV_A, red), clear(RTV_B, green);
    run(0);
    check("clears alone", A, 0, RED, RED), check("clears alone", B, 0, GREEN, GREEN);
    next(), targets(1, RTV_A, 0, 0), clear(RTV_A, blue), draw(FLAT, green, 0, 0, 4), clear(RTV_B, blue);
    run(0);
    check("drawn in", A, 0, GREEN, BLUE), check("drawn in", B, 0, BLUE, BLUE);

    // Clears that wait past passes on other targets, for the pass that draws on them: in the same list and a later one, twice.
    next(), clear(RTV_B, blue), clear(RTV_LAYER1, red), targets(1, RTV_A, 0, 0), clear(RTV_A, red), draw(FLAT, green, 0, 0, 4);
    order_words();
    targets(1, RTV_LAYER0, 0, 0), draw(FLAT, green, 0, 0, 8);
    next(), targets(1, RTV_A, 0, 0), draw(FLAT, blue, 0, 4, 8);
    next(), targets(1, RTV_B, 0, 0), draw(FLAT, green, 0, 4, 8), targets(1, RTV_LAYER1, 0, 0), draw(FLAT, blue, 0, 0, 4);
    run(1);
    check("waits", A, 0, GREEN, BLUE), check("waits", B, 0, BLUE, GREEN), check("waits", ARRAY, 0, GREEN, GREEN), check("waits", ARRAY, 1, BLUE, RED);
    // The same image cleared again, other passes between and after: the last stands.
    next(), clear(RTV_B, red), targets(1, RTV_A, 0, 0), draw(FLAT, red, 0, 0, 8), clear(RTV_B, green), draw(FLAT, blue, 0, 0, 4);
    run(0);
    check("waits, cleared again", A, 0, BLUE, RED), check("waits, cleared again", B, 0, GREEN, GREEN);
    // The first waits for the second, which waits for nothing: a barrier names the image before a pass attaches it.
    next(), clear(RTV_B, red), targets(1, RTV_A, 0, 0), draw(FLAT, red, 0, 0, 8), clear(RTV_B, blue), draw(FLAT, green, 0, 0, 4);
    barrier(resources[B], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barrier(resources[B], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    targets(1, RTV_A, 0, 0), draw(FLAT, green, 0, 4, 8), targets(1, RTV_B, 0, 0), draw(FLAT, green, 0, 0, 4);
    run(0);
    check("waits for a clear", A, 0, GREEN, GREEN), check("waits for a clear", B, 0, GREEN, BLUE);
    // One that waits for a pass on part of what it clears, and one whose image is copied from first, after a barrier.
    next(), clear(RTV_LAYERS, red), clear(RTV_B, blue), targets(1, RTV_A, 0, 0), draw(FLAT, red, 0, 0, 8);
    barrier(resources[B], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barrier(resources[A], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12GraphicsCommandList_CopyResource(l, resources[A], resources[B]);
    barrier(resources[A], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
    barrier(resources[B], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    targets(1, RTV_LAYER0, 0, 0), draw(FLAT, blue, 0, 0, 4), targets(1, RTV_B, 0, 0), draw(FLAT, green, 0, 0, 4);
    run(0);
    check("read between", A, 0, BLUE, BLUE), check("read between", B, 0, GREEN, BLUE);
    check("part of it", ARRAY, 0, BLUE, RED), check("part of it", ARRAY, 1, RED, RED);
    // The same cleared through a view, which only the barrier tells is the image copied from.
    next(), clear(RTV_SRGB, blue), clear(RTV_A, red), targets(1, RTV_B, 0, 0), draw(FLAT, red, 0, 0, 8);
    barrier(resources[TYPELESS], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barrier(resources[A], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12GraphicsCommandList_CopyResource(l, resources[A], resources[TYPELESS]);
    barrier(resources[A], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
    barrier(resources[TYPELESS], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    clear(RTV_SRGB, green);
    run(0);
    check("view read between", A, 0, BLUE, BLUE), check("view read between", TYPELESS, 0, GREEN, GREEN);
    // Depth cleared before a pass without it: the draws after pass where it is above 0.6 and stencil is 3.
    next(), clear_depth(whole, 0.9f, 3), clear(RTV_A, red), targets(1, RTV_A, 0, 0), draw(FLAT, blue, 0, 0, 4);
    targets(1, RTV_A, 0, 1), draw(STENCIL, green, 0.6f, 4, 8);
    run(0);
    check("depth waits", A, 0, BLUE, GREEN);

    // Layers: a clear of both, before and after one of the layer drawn; a clear of the other layer.
    next(), clear(RTV_LAYERS, red), clear(RTV_LAYER0, blue), targets(1, RTV_LAYER0, 0, 0), draw(FLAT, green, 0, 0, 4);
    run(0);
    check("layers, then one", ARRAY, 0, GREEN, BLUE), check("layers, then one", ARRAY, 1, RED, RED);
    next(), clear(RTV_LAYER0, blue), clear(RTV_LAYERS, red), targets(1, RTV_LAYER0, 0, 0), draw(FLAT, green, 0, 0, 4);
    run(0);
    check("one, then layers", ARRAY, 0, GREEN, RED), check("one, then layers", ARRAY, 1, RED, RED);
    next(), clear(RTV_LAYER1, blue), clear(RTV_LAYER0, blue), targets(1, RTV_LAYER0, 0, 0), draw(FLAT, green, 0, 0, 4);
    run(0);
    check("each layer", ARRAY, 0, GREEN, BLUE), check("each layer", ARRAY, 1, BLUE, BLUE);

    // Passes over one layer and the other by turns: each layer's draws stay in order, though the layers' passes need not.
    next();
    for (int k = 0; k < 8; k++) {
        const int last = k >= 6;
        targets(1, k & 1 ? RTV_LAYER1 : RTV_LAYER0, 0, 0);
        draw(FLAT, red, 0, 0, 8), draw(FLAT, last ? k & 1 ? blue : green : red, 0, 0, 4);
    }
    run(1);
    check("layers by turns", ARRAY, 0, GREEN, RED), check("layers by turns", ARRAY, 1, BLUE, RED);
    next(), clear(RTV_LAYERS, red);
    targets(1, RTV_LAYER0, 0, 0), draw(FLAT, green, 0, 0, 8), targets(1, RTV_LAYER1, 0, 0), draw(FLAT, blue, 0, 0, 8);
    targets(1, RTV_LAYERS, 0, 0), draw(FLAT, red, 0, 4, 8), targets(1, RTV_LAYER1, 0, 0), draw(FLAT, green, 0, 0, 4);
    run(0);
    check("both layers between", ARRAY, 0, GREEN, RED), check("both layers between", ARRAY, 1, GREEN, BLUE);

    // A clear through a view of another format keeps its conversion.
    next(), clear(RTV_SRGB, half), targets(1, RTV_UNORM, 0, 0), draw(FLAT, green, 0, 0, 4);
    run(0);
    check("sRGB clear", TYPELESS, 0, GREEN, 0xffbcbcbcu);

    // The view determines the conversion even on a fully typed color target.
    // Exact byte values avoid the device-dependent rounding of 127.5 in a UNORM clear.
    const float linear[4] = {51.0f / 255, 102.0f / 255, 153.0f / 255, 1};
    next(), clear(RTV_LINEAR_ON_SRGB, linear), targets(1, RTV_LINEAR_ON_SRGB, 0, 0), draw(FLAT, red, 0, 0, 4);
    clear(RTV_SRGB_ON_A, half);
    run(0);
    check("linear rendering into sRGB", SRGB, 0, RED, 0xff996633u);
    check("sRGB clear into linear", A, 0, 0xffbcbcbcu, 0xffbcbcbcu);

    // Depth and stencil cleared apart: each keeps the other. The draws pass where depth is above 0.6 and stencil is 3.
    next(), clear(RTV_A, red), clear_depth(whole, 0.1f, 9);
    clear_depth(D3D12_CLEAR_FLAG_DEPTH, 0.9f, 7), clear_depth(D3D12_CLEAR_FLAG_STENCIL, 0.2f, 3);
    targets(1, RTV_A, 0, 1), draw(STENCIL, green, 0.6f, 0, 8);
    run(0);
    check("depth, then stencil", A, 0, GREEN, GREEN);
    next(), clear(RTV_A, red), clear_depth(D3D12_CLEAR_FLAG_STENCIL, 0.2f, 4), targets(1, RTV_A, 0, 1), draw(STENCIL, green, 0.6f, 0, 8);
    run(0);
    check("stencil alone", A, 0, RED, RED);
    next(), clear(RTV_A, red), clear_depth(D3D12_CLEAR_FLAG_STENCIL, 0.2f, 3), targets(1, RTV_A, 0, 1), draw(STENCIL, green, 0.6f, 0, 8);
    run(0);
    check("depth kept", A, 0, GREEN, GREEN);

    // A list's depth bias and wireframe do not reach the next list's draws in the same pass.
    next(), clear(RTV_A, red), clear(RTV_B, red), clear_depth(whole, 0.5f, 3);
    targets(1, RTV_A, 0, 1), draw(BIASED, blue, 1.0f, 0, 8);
    next(), targets(1, RTV_A, 0, 1), draw(STENCIL, green, 0.75f, 0, 8);
    run(0);
    check("bias before", A, 0, BLUE, BLUE);
    next(), clear(RTV_A, red), targets(1, RTV_A, 0, 0), draw(LINES, red, 0, 0, 8);
    next(), targets(1, RTV_A, 0, 0), draw(FLAT, green, 0, 0, 8);
    run(0);
    check("wireframe before", A, 0, GREEN, GREEN);

    // A list drawing to another target than the one before, and one without its depth.
    next(), clear(RTV_A, red), clear(RTV_B, red), clear_depth(whole, 0.5f, 3), targets(1, RTV_A, 0, 1), draw(STENCIL, green, 0.25f, 0, 8);
    next(), targets(1, RTV_B, 0, 1), draw(STENCIL, green, 0.25f, 0, 4);
    next(), targets(1, RTV_B, 0, 0), draw(FLAT, blue, 0, 4, 8);
    run(0);
    check("another target", A, 0, GREEN, GREEN), check("another target", B, 0, GREEN, BLUE);

    // A list beginning with a clear of what the one before drew.
    next(), targets(1, RTV_A, 0, 0), draw(FLAT, green, 0, 0, 8);
    next(), clear(RTV_A, blue), targets(1, RTV_A, 0, 0), draw(FLAT, red, 0, 4, 8);
    run(0);
    check("cleared again", A, 0, BLUE, RED);

    // Words one list's pixels write and the next's read, on the same target: a barrier at the end of the first list, at the
    // start of the second, and in a list between them.
    for (int where = 0; where < 3; where++) {
        // The words start as zeros each time (the array's second layer, cleared to nothing).
        const float zero[4] = {0, 0, 0, 0};
        next(), clear(RTV_LAYER1, zero);
        barrier(resources[ARRAY], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        barrier(words, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION from = {resources[ARRAY], D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = 1}};
        D3D12_TEXTURE_COPY_LOCATION to = {words, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                          {.PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, SIDE, SIDE, 1, PITCH}}}};
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
        barrier(resources[ARRAY], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        barrier(words, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        targets(1, RTV_A, 0, 0), draw(WRITE, blue, 0, 0, 8);
        if (where == 0) order_words();
        if (where == 2) next(), order_words();
        next();
        if (where == 1) order_words();
        targets(1, RTV_A, 0, 0), draw(READ, blue, 0, 0, 8);
        run(0);
        check(where == 0 ? "barrier after" : where == 1 ? "barrier before" : "barrier between", A, 0, GREEN, GREEN);
    }
    printf("passes: %d wrong\n", wrong);
    return wrong != 0;
}
