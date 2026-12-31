/* Clears in the middle of drawing: of a bound view, which goes on inside the open pass, and of other views of the same
 * textures, which cannot; whole ones, whatever the viewport, and ClearView's rectangles; with occlusion queries counting, which count no
 * clear. Random orders of them and of draws testing depth and stencil, beside the same on the CPU (tests/scene/model.h). The stages are
 * tests/d3d11/output.hlsl's. */
#include <tezhip/d3d11.h>
#include <stdlib.h>
#include "../scene/model.h"
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static void *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/output.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    void *bytes = malloc(1 << 16);
    *size = fread(bytes, 1, 1 << 16, f);
    fclose(f);
    return bytes;
}

static ID3D11Texture2D *texture(DXGI_FORMAT format, UINT bind) {
    D3D11_TEXTURE2D_DESC desc = {.Width = SIDE, .Height = SIDE, .MipLevels = 1, .ArraySize = LAYERS, .Format = format, .SampleDesc = {1, 0},
                                 .Usage = bind ? D3D11_USAGE_DEFAULT : D3D11_USAGE_STAGING, .BindFlags = bind,
                                 .CPUAccessFlags = bind ? 0 : D3D11_CPU_ACCESS_READ};
    ID3D11Texture2D *t = NULL;
    return d->lpVtbl->CreateTexture2D(d, &desc, NULL, &t) == S_OK ? t : NULL;
}

static void floats(uint32_t color, float out[4]) {
    for (int k = 0; k < 4; k++) out[k] = (float)(color >> (8 * k) & 0xff) / 255;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    ID3D11DeviceContext1 *ctx1 = NULL;
    EXPECT(ctx->lpVtbl->QueryInterface(ctx, &IID_ID3D11DeviceContext1, (void **)&ctx1) == S_OK);
    size_t vs_size, ps_size;
    void *vs_code = load(directory, "vs_main", &vs_size), *ps_code = load(directory, "ps_two", &ps_size);
    EXPECT(vs_code && ps_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK && d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);
    const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vs_code, vs_size, &layout) == S_OK);

    /* Each slot's texture and views of its layers, twice: the second views name what the first do. */
    ID3D11Texture2D *colors[SLOTS], *depth = texture(DXGI_FORMAT_D24_UNORM_S8_UINT, D3D11_BIND_DEPTH_STENCIL);
    ID3D11RenderTargetView *views[SLOTS][LAYERS][2];
    ID3D11DepthStencilView *depths[LAYERS][2];
    EXPECT(depth);
    for (int s = 0; s < SLOTS; s++) EXPECT((colors[s] = texture(DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET)) != NULL);
    for (UINT layer = 0; layer < LAYERS; layer++)
        for (int k = 0; k < 2; k++) {
            const D3D11_RENDER_TARGET_VIEW_DESC r = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY,
                                                     .Texture2DArray = {0, layer, 1}};
            for (int s = 0; s < SLOTS; s++)
                EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)colors[s], &r, &views[s][layer][k]) == S_OK);
            const D3D11_DEPTH_STENCIL_VIEW_DESC z = {.Format = DXGI_FORMAT_D24_UNORM_S8_UINT, .ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY,
                                                     .Texture2DArray = {0, layer, 1}};
            EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)depth, &z, &depths[layer][k]) == S_OK);
        }
    ID3D11Texture2D *staging = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 0), *deep = texture(DXGI_FORMAT_D24_UNORM_S8_UINT, 0);
    EXPECT(staging && deep);

    /* Tests by depth and stencil mode. */
    ID3D11DepthStencilState *states[2][3];
    for (int z = 0; z < 2; z++)
        for (int s = 0; s < 3; s++) {
            const D3D11_DEPTH_STENCILOP_DESC face = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, s == 1 ? D3D11_STENCIL_OP_REPLACE : D3D11_STENCIL_OP_KEEP,
                                                     s == 1 ? D3D11_COMPARISON_ALWAYS : D3D11_COMPARISON_EQUAL};
            const D3D11_DEPTH_STENCIL_DESC desc = {.DepthEnable = z, .DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, .DepthFunc = D3D11_COMPARISON_LESS,
                                                   .StencilEnable = s != 0, .StencilReadMask = 0xff, .StencilWriteMask = 0xff, .FrontFace = face, .BackFace = face};
            EXPECT(d->lpVtbl->CreateDepthStencilState(d, &desc, &states[z][s]) == S_OK);
        }
    const D3D11_RASTERIZER_DESC solid = {.FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_NONE, .DepthClipEnable = 1};
    ID3D11RasterizerState *raster = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &solid, &raster) == S_OK);
    ID3D11Buffer *vertices = NULL, *constants = NULL;
    D3D11_BUFFER_DESC bd = {.ByteWidth = 72, .Usage = D3D11_USAGE_DYNAMIC, .BindFlags = D3D11_BIND_VERTEX_BUFFER, .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &vertices) == S_OK);
    bd.ByteWidth = 32, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &constants) == S_OK);
    ID3D11Query *query = NULL;
    const D3D11_QUERY_DESC qd = {D3D11_QUERY_OCCLUSION, 0};
    EXPECT(d->lpVtbl->CreateQuery(d, &qd, &query) == S_OK);

    const UINT stride = 12, zero = 0;
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vertices, &stride, &zero);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &constants);
    ctx->lpVtbl->RSSetState(ctx, raster);

    static Model m;
    for (int round = 0; round < 40; round++) {
        float color[4];
        for (int layer = 0; layer < LAYERS; layer++) {
            for (int s = 0; s < SLOTS; s++) {
                const uint32_t c = pick_color();
                floats(c, color);
                ctx->lpVtbl->ClearRenderTargetView(ctx, views[s][layer][0], color);
                model_clear_color(&m, s, layer, whole_area, c);
            }
            ctx->lpVtbl->ClearDepthStencilView(ctx, depths[layer][0], 3, 1, 0);
            model_clear_depth(&m, layer, whole_area, 3, 1, 0);
        }
        int bound[SLOTS] = {0, 0}, bound_depth = 0, rebind = 1, counting = 0;
        unsigned counted = 0;
        for (int step = 0; step < 32; step++) {
            if (rebind || pick(8) == 0) {
                for (int s = 0; s < SLOTS; s++) bound[s] = s == 1 && pick(4) == 0 ? -1 : (int)pick(LAYERS);
                bound_depth = pick(6) == 0 ? -1 : (int)pick(LAYERS);
                ID3D11RenderTargetView *targets[SLOTS] = {views[0][bound[0]][0], bound[1] < 0 ? NULL : views[1][bound[1]][0]};
                ctx->lpVtbl->OMSetRenderTargets(ctx, SLOTS, targets, bound_depth < 0 ? NULL : depths[bound_depth][0]);
                rebind = 0;
            }
            const unsigned kind = pick(10);
            /* Mostly what is bound; else either layer, and either view. */
            const int own = pick(4) != 0, twin = pick(6) == 0;
            if (kind < 5) {
                Area view = whole_area;
                if (pick(3) == 0) view = pick_area();
                const D3D11_VIEWPORT viewport = {(float)view.x0, (float)view.y0, (float)(view.x1 - view.x0), (float)(view.y1 - view.y0), 0, 1};
                ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
                const Area area = pick(2) ? view : meet(view, pick_area());
                const Tests t = {(int)pick(2), (int)pick(3), pick(3)};
                const float z = pick_depth();
                const uint32_t c[SLOTS] = {pick_color(), pick_color()};
                ctx->lpVtbl->OMSetDepthStencilState(ctx, states[t.depth][t.stencil], t.reference);
                D3D11_MAPPED_SUBRESOURCE mapped;
                EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
                floats(c[0], mapped.pData), floats(c[1], (float *)mapped.pData + 4);
                ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)constants, 0);
                if (area.x0 >= area.x1 || area.y0 >= area.y1) continue;
                const float l = 2 * (float)(area.x0 - view.x0) / viewport.Width - 1, r = 2 * (float)(area.x1 - view.x0) / viewport.Width - 1;
                const float u = 1 - 2 * (float)(area.y0 - view.y0) / viewport.Height, b = 1 - 2 * (float)(area.y1 - view.y0) / viewport.Height;
                const float corners[18] = {l, u, z, r, u, z, l, b, z, l, b, z, r, u, z, r, b, z};
                EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)vertices, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
                memcpy(mapped.pData, corners, sizeof(corners));
                ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)vertices, 0);
                ctx->lpVtbl->Draw(ctx, 6, 0);
                counted += model_draw(&m, bound, bound_depth, area, t, z, c);
            } else if (kind < 7) {
                const int s = (int)pick(SLOTS), layer = own && bound[s] >= 0 ? bound[s] : (int)pick(LAYERS);
                const uint32_t c = pick_color();
                floats(c, color);
                if (pick(2)) {
                    ctx->lpVtbl->ClearRenderTargetView(ctx, views[s][layer][twin], color);
                    model_clear_color(&m, s, layer, whole_area, c);
                } else {
                    const Area areas[2] = {pick_area(), pick_area()};
                    const D3D11_RECT rects[2] = {{areas[0].x0, areas[0].y0, areas[0].x1, areas[0].y1}, {areas[1].x0, areas[1].y0, areas[1].x1, areas[1].y1}};
                    ctx1->lpVtbl->ClearView(ctx1, (ID3D11View *)views[s][layer][twin], color, rects, 2);
                    for (int k = 0; k < 2; k++) model_clear_color(&m, s, layer, areas[k], c);
                }
            } else if (kind < 9) {
                const int layer = own && bound_depth >= 0 ? bound_depth : (int)pick(LAYERS);
                const unsigned aspects = 1 + pick(3), stencil = pick(3);
                const float z = pick_depth();
                ctx->lpVtbl->ClearDepthStencilView(ctx, depths[layer][twin], aspects, z, (UINT8)stencil);
                model_clear_depth(&m, layer, whole_area, aspects, z, stencil);
            } else if (!counting) {
                ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)query);
                counting = 1, counted = 0;
            } else {
                ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)query);
                counting = 0;
                UINT64 samples = 0;
                HRESULT hr;
                while ((hr = ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)query, &samples, sizeof(samples), 0)) == S_FALSE) {}
                EXPECT(hr == S_OK);
                if (samples != counted) {
                    fprintf(stderr, "round %d step %d: %llu samples, expected %u\n", round, step, (unsigned long long)samples, counted);
                    return 1;
                }
            }
        }
        if (counting) ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)query);
        char what[32];
        snprintf(what, sizeof(what), "round %d", round);
        D3D11_MAPPED_SUBRESOURCE mapped;
        for (int s = 0; s < SLOTS; s++) {
            ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)colors[s]);
            for (int layer = 0; layer < LAYERS; layer++) {
                EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, (UINT)layer, D3D11_MAP_READ, 0, &mapped) == S_OK);
                if (!same_colors(what, &m, s, layer, mapped.pData, mapped.RowPitch, ~0u)) return 1;
                ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, (UINT)layer);
            }
        }
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)deep, (ID3D11Resource *)depth);
        for (int layer = 0; layer < LAYERS; layer++) {
            EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)deep, (UINT)layer, D3D11_MAP_READ, 0, &mapped) == S_OK);
            for (int p = 0; p < PIXELS; p++) {
                uint32_t word;
                memcpy(&word, (const char *)mapped.pData + (size_t)(p / SIDE) * mapped.RowPitch + (size_t)(p % SIDE) * 4, 4);
                const double off = (double)(word & 0xffffff) - (double)m.depth[layer][p] * 0xffffff;
                if (off > 1 || off < -1 || word >> 24 != m.stencil[layer][p]) {
                    fprintf(stderr, "%s: depth layer %d (%d, %d) is %08x, expected %g and stencil %u\n", what, layer, p % SIDE, p / SIDE, word,
                            m.depth[layer][p], m.stencil[layer][p]);
                    return 1;
                }
            }
            ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)deep, (UINT)layer);
        }
    }
    free(vs_code);
    free(ps_code);
    printf("d3d11 clears between draws: ok\n");
    return 0;
}
