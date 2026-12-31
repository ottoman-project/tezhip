// Clears in the middle of drawing: of bound views, which go on inside the open pass, and of other views, which cannot;
// whole ones, whatever the viewport, and rectangles; with occlusion queries counting, which count no clear. Random orders of them and of
// draws testing depth and stencil, beside the same on the CPU (tests/scene/model.h).
// Arguments: the vertex and pixel stages' DXBC (targets.vs.dxbc, targets.ps.dxbc).
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdlib.h>
#include "../scene/model.h"
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

enum { ROUNDS = 40, STEPS = 32, QUERIES = STEPS };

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

// A DXBC container holding one RTS0 part: 8 root constants at b0, visible to every stage.
static size_t root_signature(uint8_t *out) {
    uint8_t part[24 + 12 + 12];
    put(part + 0, 1);
    put(part + 4, 1);
    put(part + 8, 24);
    put(part + 12, 0);
    put(part + 16, 48);
    put(part + 20, 0);
    put(part + 24, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS);
    put(part + 28, D3D12_SHADER_VISIBILITY_ALL);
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

static ID3D12Resource *texture(ID3D12Device *d, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIDE, .Height = SIDE, .DepthOrArraySize = LAYERS,
                                .MipLevels = 1, .Format = format, .SampleDesc = {1, 0}, .Flags = flags};
    ID3D12Resource *r = NULL;
    HRESULT made = ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return made == S_OK ? r : NULL;
}

static ID3D12Resource *readback(ID3D12Device *d, UINT64 size) {
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = size, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
                                .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    HRESULT made = ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                        &IID_ID3D12Resource, (void **)&r);
    return made == S_OK ? r : NULL;
}

static void transition(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}

// Slot 0 is RGBA8; slot 1 R32_FLOAT, where draws write their depth. A color for the slot, and its clear value.
static uint32_t slot_color(int slot, float out[4]) {
    memset(out, 0, 16);
    uint32_t word;
    if (slot == 0) {
        word = pick_color();
        for (int k = 0; k < 4; k++) out[k] = (float)(word >> (8 * k) & 0xff) / 255;
    } else {
        out[0] = 2 + (float)pick(8);
        memcpy(&word, out, 4);
    }
    return word;
}

static D3D12_CPU_DESCRIPTOR_HANDLE at(D3D12_CPU_DESCRIPTOR_HANDLE start, UINT size, int k) {
    start.ptr += (SIZE_T)size * (SIZE_T)k;
    return start;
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
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    uint8_t blob[128];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);

    // Pipelines by depth and stencil mode, and one without a depth-stencil target.
    ID3D12PipelineState *states[2][3], *plain = NULL;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .VS = {vs, vs_size}, .PS = {ps, ps_size}, .SampleMask = UINT32_MAX,
        .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE},
        .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, .NumRenderTargets = SLOTS,
        .RTVFormats = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32_FLOAT}, .SampleDesc = {1, 0}};
    for (int s = 0; s < SLOTS; s++) pd.BlendState.RenderTarget[s].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&plain) == S_OK);
    pd.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
    for (int z = 0; z < 2; z++)
        for (int s = 0; s < 3; s++) {
            const D3D12_DEPTH_STENCILOP_DESC face = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, s == 1 ? D3D12_STENCIL_OP_REPLACE : D3D12_STENCIL_OP_KEEP,
                                                     s == 1 ? D3D12_COMPARISON_FUNC_ALWAYS : D3D12_COMPARISON_FUNC_EQUAL};
            pd.DepthStencilState = (D3D12_DEPTH_STENCIL_DESC){.DepthEnable = z, .DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL,
                .DepthFunc = D3D12_COMPARISON_FUNC_LESS, .StencilEnable = s != 0, .StencilReadMask = 0xff, .StencilWriteMask = 0xff,
                .FrontFace = face, .BackFace = face};
            EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&states[z][s]) == S_OK);
        }

    ID3D12Resource *colors[SLOTS] = {
        texture(d, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET),
        texture(d, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET)};
    ID3D12Resource *depth = texture(d, DXGI_FORMAT_D24_UNORM_S8_UINT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    ID3D12Resource *copied = readback(d, 256 * SIDE * LAYERS * SLOTS), *samples = readback(d, 8 * QUERIES);
    EXPECT(colors[0] && colors[1] && depth && copied && samples);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = SLOTS * LAYERS};
    ID3D12DescriptorHeap *rtvs = NULL, *dsvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&dsvs) == S_OK);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(dsvs);
    const UINT rtv_size = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const UINT dsv_size = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    for (UINT layer = 0; layer < LAYERS; layer++) {
        for (int s = 0; s < SLOTS; s++) {
            const D3D12_RENDER_TARGET_VIEW_DESC r = {.Format = pd.RTVFormats[s], .ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY,
                                                     .Texture2DArray = {.FirstArraySlice = layer, .ArraySize = 1}};
            ID3D12Device_CreateRenderTargetView(d, colors[s], &r, at(rtv, rtv_size, s * LAYERS + (int)layer));
        }
        const D3D12_DEPTH_STENCIL_VIEW_DESC z = {.Format = DXGI_FORMAT_D24_UNORM_S8_UINT, .ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY,
                                                 .Texture2DArray = {.FirstArraySlice = layer, .ArraySize = 1}};
        ID3D12Device_CreateDepthStencilView(d, depth, &z, at(dsv, dsv_size, (int)layer));
    }
    D3D12_QUERY_HEAP_DESC qh = {.Type = D3D12_QUERY_HEAP_TYPE_OCCLUSION, .Count = QUERIES};
    ID3D12QueryHeap *queries = NULL;
    EXPECT(ID3D12Device_CreateQueryHeap(d, &qh, &IID_ID3D12QueryHeap, (void **)&queries) == S_OK);

    static Model m;
    for (int round = 0; round < ROUNDS; round++) {
        EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK && ID3D12GraphicsCommandList_Reset(l, a, plain) == S_OK);
        ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
        ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        float value[4];
        for (int layer = 0; layer < LAYERS; layer++) {
            for (int s = 0; s < SLOTS; s++) {
                const uint32_t c = slot_color(s, value);
                ID3D12GraphicsCommandList_ClearRenderTargetView(l, at(rtv, rtv_size, s * LAYERS + layer), value, 0, NULL);
                model_clear_color(&m, s, layer, whole_area, c);
            }
            ID3D12GraphicsCommandList_ClearDepthStencilView(l, at(dsv, dsv_size, layer), D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1, 0, 0, NULL);
            model_clear_depth(&m, layer, whole_area, 3, 1, 0);
        }
        int bound[SLOTS] = {0, 0}, bound_depth = 0, counting = 0;
        unsigned counted = 0, expected[QUERIES];
        UINT ended = 0;
        for (int step = 0; step < STEPS; step++) {
            if (step == 0 || pick(8) == 0) {
                for (int s = 0; s < SLOTS; s++) bound[s] = (int)pick(LAYERS);
                bound_depth = pick(6) == 0 ? -1 : (int)pick(LAYERS);
                const D3D12_CPU_DESCRIPTOR_HANDLE targets[SLOTS] = {at(rtv, rtv_size, bound[0]), at(rtv, rtv_size, LAYERS + bound[1])};
                const D3D12_CPU_DESCRIPTOR_HANDLE deep = at(dsv, dsv_size, bound_depth);
                ID3D12GraphicsCommandList_OMSetRenderTargets(l, SLOTS, targets, FALSE, bound_depth < 0 ? NULL : &deep);
            }
            const unsigned kind = pick(10);
            const int own = pick(4) != 0;   // mostly what is bound, else either layer
            const UINT count = pick(3);
            const Area areas[2] = {pick_area(), pick_area()};
            const D3D12_RECT rects[2] = {{areas[0].x0, areas[0].y0, areas[0].x1, areas[0].y1}, {areas[1].x0, areas[1].y0, areas[1].x1, areas[1].y1}};
            if (kind < 5) {
                const Area area = pick(3) == 0 ? areas[0] : whole_area;
                const D3D12_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
                const D3D12_RECT scissor = {area.x0, area.y0, area.x1, area.y1};
                ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
                ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
                const Tests t = {(int)pick(2), (int)pick(3), pick(3)};
                ID3D12GraphicsCommandList_SetPipelineState(l, bound_depth < 0 ? plain : states[t.depth][t.stencil]);
                ID3D12GraphicsCommandList_OMSetStencilRef(l, t.reference);
                float values[8] = {-1, 1, pick_depth(), 0};
                uint32_t c[SLOTS] = {slot_color(0, values + 4)};
                memcpy(&c[1], &values[2], 4);
                ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, values, 0);
                ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
                counted += model_draw(&m, bound, bound_depth, area, t, values[2], c);
            } else if (kind < 7) {
                const int s = (int)pick(SLOTS), layer = own ? bound[s] : (int)pick(LAYERS);
                const uint32_t c = slot_color(s, value);
                ID3D12GraphicsCommandList_ClearRenderTargetView(l, at(rtv, rtv_size, s * LAYERS + layer), value, count, count ? rects : NULL);
                for (UINT k = 0; k < (count ? count : 1); k++) model_clear_color(&m, s, layer, count ? areas[k] : whole_area, c);
            } else if (kind < 9) {
                const int layer = own && bound_depth >= 0 ? bound_depth : (int)pick(LAYERS);
                const unsigned aspects = 1 + pick(3), stencil = pick(3);
                const float z = pick_depth();
                ID3D12GraphicsCommandList_ClearDepthStencilView(l, at(dsv, dsv_size, layer), (D3D12_CLEAR_FLAGS)aspects, z, (UINT8)stencil, count,
                                                                count ? rects : NULL);
                for (UINT k = 0; k < (count ? count : 1); k++) model_clear_depth(&m, layer, count ? areas[k] : whole_area, aspects, z, stencil);
            } else if (!counting) {
                ID3D12GraphicsCommandList_BeginQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, ended);
                counting = 1, counted = 0;
            } else {
                ID3D12GraphicsCommandList_EndQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, ended);
                expected[ended++] = counted, counting = 0;
            }
        }
        if (counting) {
            ID3D12GraphicsCommandList_EndQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, ended);
            expected[ended++] = counted;
        }
        // What the depth-stencil textures hold, in the colors: their stencil values, then what is behind each depth.
        const D3D12_RECT all = {0, 0, SIDE, SIDE};
        ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &all);
        for (int layer = 0; layer < LAYERS; layer++) {
            const D3D12_CPU_DESCRIPTOR_HANDLE targets[SLOTS] = {at(rtv, rtv_size, layer), at(rtv, rtv_size, LAYERS + layer)};
            const D3D12_CPU_DESCRIPTOR_HANDLE deep = at(dsv, dsv_size, layer);
            const int layers[SLOTS] = {layer, layer};
            ID3D12GraphicsCommandList_OMSetRenderTargets(l, SLOTS, targets, FALSE, &deep);
            const D3D12_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
            ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
            for (unsigned k = 0; k < 6; k++) {
                const Tests t = {k >= 3, k < 3 ? 2 : 0, k};
                float values[8] = {-1, 1, k < 3 ? 0.0f : 0.75f - 0.25f * (float)(k - 3), 0, k & 1, k >> 1 & 1, k >> 2, 1};
                uint32_t c[SLOTS] = {(k & 1 ? 0xffu : 0) | (k & 2 ? 0xff00u : 0) | (k & 4 ? 0xff0000u : 0) | 0xff000000u};
                memcpy(&c[1], &values[2], 4);
                if (k >= 3 && layer == 0) continue;   // layer 0's colors keep its stencil's
                ID3D12GraphicsCommandList_SetPipelineState(l, states[t.depth][t.stencil]);
                ID3D12GraphicsCommandList_OMSetStencilRef(l, t.reference);
                ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, values, 0);
                ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
                model_draw(&m, layers, layer, whole_area, t, values[2], c);
            }
        }
        if (ended) ID3D12GraphicsCommandList_ResolveQueryData(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 0, ended, samples, 0);
        for (int s = 0; s < SLOTS; s++) {
            transition(l, colors[s], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
            for (int layer = 0; layer < LAYERS; layer++) {
                D3D12_TEXTURE_COPY_LOCATION to = {.pResource = copied, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                    .PlacedFootprint = {.Offset = (UINT64)(s * LAYERS + layer) * 256 * SIDE, .Footprint = {pd.RTVFormats[s], SIDE, SIDE, 1, 256}}};
                D3D12_TEXTURE_COPY_LOCATION from = {.pResource = colors[s], .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = (UINT)layer};
                ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
            }
            transition(l, colors[s], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
        EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
        ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l);
        EXPECT(ID3D12CommandQueue_Signal(q, f, (UINT64)round + 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, (UINT64)round + 1, NULL) == S_OK);
        const uint8_t *bytes = NULL;
        const UINT64 *passed = NULL;
        EXPECT(ID3D12Resource_Map(copied, 0, NULL, (void **)&bytes) == S_OK && ID3D12Resource_Map(samples, 0, NULL, (void **)&passed) == S_OK);
        for (UINT k = 0; k < ended; k++)
            if (passed[k] != expected[k]) {
                fprintf(stderr, "round %d: query %u counts %llu samples, expected %u\n", round, k, (unsigned long long)passed[k], expected[k]);
                return 1;
            }
        char what[32];
        snprintf(what, sizeof what, "round %d", round);
        for (int s = 0; s < SLOTS; s++)
            for (int layer = 0; layer < LAYERS; layer++)
                if (!same_colors(what, &m, s, layer, bytes + (size_t)(s * LAYERS + layer) * 256 * SIDE, 256, ~0u)) return 1;
        ID3D12Resource_Unmap(copied, 0, NULL);
        ID3D12Resource_Unmap(samples, 0, NULL);
    }
    free(vs);
    free(ps);
    printf("d3d12 clears between draws: ok\n");
    return 0;
}
