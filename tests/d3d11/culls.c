/* Cull distances, which Metal does not take: Tezhip's Metal pixel
 * stages discard the fragments of a primitive every vertex of which has one cull distance negative. A strip of two
 * triangles over an 8 x 8 target (the upper-left one of vertices 0, 1, 2, the lower-right one of 1, 2, 3), two cull
 * distances a vertex:
 * - all kept: both drawn; the first distance negative at 0, 1, 2: the upper-left culled; at 1, 2, 3: the lower-right;
 * - each vertex with a negative distance but no distance negative at all three of a triangle's: both drawn;
 * - every distance negative: neither;
 * - the same written by a geometry stage (the vertex stage handing the distances on as a varying: a geometry stage
 *   reading SV_CullDistance inputs is refused).
 * On host Vulkan, whose MoltenVK takes no CullDistance either, the vertex stage hands kept flags on and the pixel stage
 * masks culled fragments' samples (rumi.kir_culls): the vertex stage's cases there too (no geometry stage). */
#include <tezhip/d3d11.h>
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
#define SIDE 8

static const char *directory = "tests/d3d11";
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
static ID3D11Texture2D *target, *staging;
static ID3D11RenderTargetView *rtv;
static ID3D11Buffer *vb;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/culls.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *bytes = malloc(*size);
    if (fread(bytes, 1, *size, f) != *size) { free(bytes); bytes = NULL; }
    fclose(f);
    return bytes;
}

struct vertex { float x, y, cull[2]; };

/* Draws the strip with the vertices' distances `first` and `second`, and answers whether each triangle drew
 * (texels (1, 1) and (6, 6)). */
static int draw(const float first[4], const float second[4], int drawn[2]) {
    const float positions[4][2] = {{-1, 1}, {1, 1}, {-1, -1}, {1, -1}};
    struct vertex vertices[4];
    for (int k = 0; k < 4; ++k) {
        vertices[k].x = positions[k][0];
        vertices[k].y = positions[k][1];
        vertices[k].cull[0] = first[k];
        vertices[k].cull[1] = second[k];
    }
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)vb, 0, NULL, vertices, 0, 0);
    const float white[4] = {1, 1, 1, 1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, white);
    ctx->lpVtbl->Draw(ctx, 4, 0);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const unsigned *upper = (const unsigned *)((const unsigned char *)mapped.pData + 1 * mapped.RowPitch);
    const unsigned *lower = (const unsigned *)((const unsigned char *)mapped.pData + 6 * mapped.RowPitch);
    drawn[0] = upper[1] == 0xff00ff00u;
    drawn[1] = lower[6] == 0xff00ff00u;
    int clean = (upper[1] == 0xff00ff00u || upper[1] == 0xffffffffu) && (lower[6] == 0xff00ff00u || lower[6] == 0xffffffffu);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    EXPECT(clean);
    return 0;
}

static int check(const char *what, const float first[4], const float second[4], int upper, int lower) {
    int drawn[2];
    if (draw(first, second, drawn)) return 1;
    if (drawn[0] != upper || drawn[1] != lower) {
        fprintf(stderr, "%s: drew %d %d, expected %d %d\n", what, drawn[0], drawn[1], upper, lower);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D11_TARGET");
    const int metal = !where || strcmp(where, "vulkan");
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t n = 0, vs_size = 0;
    void *vs_code = load("vs_main", &vs_size);
    ID3D11VertexShader *vs = NULL;
    EXPECT(vs_code && d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    void *code = load("vs_pass", &n);
    ID3D11VertexShader *vs_pass = NULL;
    EXPECT(code && d->lpVtbl->CreateVertexShader(d, code, n, NULL, &vs_pass) == S_OK);
    free(code);
    code = load("gs_main", &n);
    ID3D11GeometryShader *gs = NULL;
    EXPECT(code && d->lpVtbl->CreateGeometryShader(d, code, n, NULL, &gs) == S_OK);
    free(code);
    code = load("ps_main", &n);
    ID3D11PixelShader *ps = NULL;
    EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps) == S_OK);
    free(code);
    const D3D11_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"CULL", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, elements, 2, vs_code, vs_size, &layout) == S_OK);
    free(vs_code);
    D3D11_BUFFER_DESC bd = {4 * sizeof(struct vertex), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &vb) == S_OK);
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    UINT stride = sizeof(struct vertex), offset = 0;
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &stride, &offset);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    /* A strip's second triangle is (1, 2, 3) in Direct3D's order; a rasterizer state culling none keeps both. */
    D3D11_RASTERIZER_DESC rd;
    memset(&rd, 0, sizeof(rd));
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = 1;
    ID3D11RasterizerState *raster = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rd, &raster) == S_OK);
    ctx->lpVtbl->RSSetState(ctx, raster);

    const float kept[4] = {1, 1, 1, 1}, upper[4] = {-1, -1, -1, 1}, lower[4] = {1, -1, -1, -1}, none[4] = {-1, -1, -1, -1};
    const float crossed_first[4] = {-1, 1, -1, 1}, crossed_second[4] = {1, -1, -1, 1};
    if (check("kept", kept, kept, 1, 1)) return 1;
    {
        for (int pass = 0; pass < (metal ? 2 : 1); ++pass) {
            if (pass == 1) {
                ctx->lpVtbl->VSSetShader(ctx, vs_pass, NULL, 0);
                ctx->lpVtbl->GSSetShader(ctx, gs, NULL, 0);
            }
            if (check("first distance, upper triangle", upper, kept, 0, 1) || check("first distance, lower triangle", lower, kept, 1, 0) ||
                check("second distance, upper triangle", kept, upper, 0, 1) || check("no distance at all three", crossed_first, crossed_second, 1, 1) ||
                check("every distance", none, none, 0, 0) || check("kept again", kept, kept, 1, 1)) {
                fprintf(stderr, "(%s)\n", pass ? "through the geometry stage" : "vertex stage alone");
                return 1;
            }
        }
    }

    ctx->lpVtbl->ClearState(ctx);
    raster->lpVtbl->Release(raster);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    vb->lpVtbl->Release(vb);
    layout->lpVtbl->Release(layout);
    ps->lpVtbl->Release(ps);
    gs->lpVtbl->Release(gs);
    vs_pass->lpVtbl->Release(vs_pass);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("culls: ok\n");
    return 0;
}
