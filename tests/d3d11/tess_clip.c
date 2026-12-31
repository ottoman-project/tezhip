/* Clip distances through tessellation and a geometry stage on Metal (tess_clip.hlsl), as X2's test_clip_distance draws them: a quad patch over the whole 8x8 target, each stage's constant buffer
 * choosing its clip distance from its own value or passing the vertices'. With the hull and domain stages:
 * - distances 1 everywhere draw the whole target green;
 * - distances -1 at the left vertices and 1 at the right clip the left half (each pixel's distance is its x);
 * - the domain stage's own distance -1 clips everything, at tessellation factors 1 and 2.
 * And with a geometry stage after them, which sets its own distances, as a mesh function on Metal that calls the
 * domain stage (whose constant buffer read crashed Apple's back end until the mesh function's set declared it):
 * - distances 1 draw everything, the left vertices' -1 clip the left half;
 * - the domain stage's -1 is the geometry stage's to replace (everything drawn);
 * - the geometry stage's own -1 clips everything.
 * Host Vulkan draws no tessellation (MoltenVK). */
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

enum { SIDE = 8 };

static const char *directory;
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
static ID3D11Texture2D *target, *staging;
static ID3D11RenderTargetView *rtv;
static ID3D11Buffer *vertices;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/tess_clip.%s.dxbc", directory, name);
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

static ID3D11Buffer *constants(unsigned use_constant, float clip_distance, float factor) {
    const unsigned values[4] = {use_constant, 0, 0, 0};
    float words[4];
    memcpy(words, values, sizeof(words));
    words[1] = clip_distance;
    words[2] = factor;
    D3D11_BUFFER_DESC desc = {.ByteWidth = 16, .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA init = {words, 0, 0};
    ID3D11Buffer *b = NULL;
    return d->lpVtbl->CreateBuffer(d, &desc, &init, &b) == S_OK ? b : NULL;
}

/* The left vertices' distances `left`, the right ones' 1. */
static void distances(float left) {
    const float data[4][5] = {{-1, -1, 0, 1, left}, {-1, 1, 0, 1, left}, {1, -1, 0, 1, 1}, {1, 1, 0, 1, 1}};
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)vertices, 0, NULL, data, 0, 0);
}

/* Draws the patch and checks columns [0, drawn_from) white (clipped) and the rest green. */
static int draw(const char *check, unsigned drawn_from) {
    const float white[4] = {1, 1, 1, 1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, white);
    ctx->lpVtbl->Draw(ctx, 4, 0);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    int status = 0;
    for (unsigned y = 0; y < SIDE && !status; y++)
        for (unsigned x = 0; x < SIDE; x++) {
            const unsigned got = ((const unsigned *)((const char *)mapped.pData + y * mapped.RowPitch))[x];
            const unsigned expected = x < drawn_from ? 0xffffffffu : 0xff00ff00u;
            if (got != expected) {
                fprintf(stderr, "%s: pixel (%u, %u) is 0x%08x, expected 0x%08x\n", check, x, y, got, expected);
                status = 1;
                break;
            }
        }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    return status;
}

int main(int argc, char **argv) {
    directory = argc > 1 ? argv[1] : "tests/d3d11";
    const char *route = getenv("TEZHIP_D3D11_TARGET");
#if !defined(__linux__) && !defined(HOST_LINUX)    /* MoltenVK has no geometry stage. */
    if (route && strcmp(route, "vulkan") == 0) {
        printf("tess_clip: host Vulkan draws no tessellation (MoltenVK)\n");
        return 0;
    }
#else
    (void)route;
#endif
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    const char *names[5] = {"vs_main", "hs_main", "ds_main", "gs_main", "ps_main"};
    void *code[5];
    size_t sizes[5];
    for (int i = 0; i < 5; i++) EXPECT((code[i] = load(names[i], &sizes[i])) != NULL);
    ID3D11VertexShader *vs = NULL;
    ID3D11HullShader *hs = NULL;
    ID3D11DomainShader *ds = NULL;
    ID3D11GeometryShader *gs = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, code[0], sizes[0], NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreateHullShader(d, code[1], sizes[1], NULL, &hs) == S_OK);
    EXPECT(d->lpVtbl->CreateDomainShader(d, code[2], sizes[2], NULL, &ds) == S_OK);
    EXPECT(d->lpVtbl->CreateGeometryShader(d, code[3], sizes[3], NULL, &gs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, code[4], sizes[4], NULL, &ps) == S_OK);

    D3D11_TEXTURE2D_DESC desc = {.Width = SIDE, .Height = SIDE, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &target) == S_OK);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &staging) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    D3D11_BUFFER_DESC vb = {.ByteWidth = 4 * 5 * sizeof(float), .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_VERTEX_BUFFER};
    EXPECT(d->lpVtbl->CreateBuffer(d, &vb, NULL, &vertices) == S_OK);
    const D3D11_INPUT_ELEMENT_DESC elements[2] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                                  {"CLIP_DISTANCE", 0, DXGI_FORMAT_R32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, elements, 2, code[0], sizes[0], &layout) == S_OK);
    for (int i = 0; i < 5; i++) free(code[i]);

    ID3D11Buffer *passing = constants(0, 0, 1), *passing2 = constants(0, 0, 2), *clipping = constants(1, -1, 1),
                 *clipping2 = constants(1, -1, 2);
    EXPECT(passing && passing2 && clipping && clipping2);
    const UINT stride = 5 * sizeof(float), offset = 0;
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vertices, &stride, &offset);
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->HSSetShader(ctx, hs, NULL, 0);
    ctx->lpVtbl->DSSetShader(ctx, ds, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->VSSetConstantBuffers(ctx, 0, 1, &passing);
    ctx->lpVtbl->HSSetConstantBuffers(ctx, 0, 1, &passing);
    ctx->lpVtbl->DSSetConstantBuffers(ctx, 0, 1, &passing);
    ctx->lpVtbl->GSSetConstantBuffers(ctx, 0, 1, &passing);

    /* Tessellation alone. */
    distances(1);
    if (draw("tessellation", 0)) return 1;
    distances(-1);
    if (draw("tessellation, left vertices -1", SIDE / 2)) return 1;
    distances(1);
    ctx->lpVtbl->DSSetConstantBuffers(ctx, 0, 1, &clipping);
    if (draw("tessellation, domain -1", SIDE)) return 1;
    ctx->lpVtbl->HSSetConstantBuffers(ctx, 0, 1, &passing2);
    ctx->lpVtbl->DSSetConstantBuffers(ctx, 0, 1, &clipping2);
    if (draw("tessellation by 2, domain -1", SIDE)) return 1;

    /* And a geometry stage. */
    ctx->lpVtbl->GSSetShader(ctx, gs, NULL, 0);
    ctx->lpVtbl->HSSetConstantBuffers(ctx, 0, 1, &passing);
    ctx->lpVtbl->DSSetConstantBuffers(ctx, 0, 1, &passing);
    if (draw("geometry", 0)) return 1;
    distances(-1);
    if (draw("geometry, left vertices -1", SIDE / 2)) return 1;
    distances(1);
    ctx->lpVtbl->DSSetConstantBuffers(ctx, 0, 1, &clipping);
    if (draw("geometry, domain -1", 0)) return 1;
    ctx->lpVtbl->GSSetConstantBuffers(ctx, 0, 1, &clipping);
    if (draw("geometry, geometry -1", SIDE)) return 1;
    ctx->lpVtbl->HSSetConstantBuffers(ctx, 0, 1, &passing2);
    ctx->lpVtbl->GSSetConstantBuffers(ctx, 0, 1, &passing2);
    if (draw("geometry by 2, domain -1", 0)) return 1;

    ctx->lpVtbl->ClearState(ctx);
    passing->lpVtbl->Release(passing);
    passing2->lpVtbl->Release(passing2);
    clipping->lpVtbl->Release(clipping);
    clipping2->lpVtbl->Release(clipping2);
    layout->lpVtbl->Release(layout);
    vertices->lpVtbl->Release(vertices);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    vs->lpVtbl->Release(vs);
    hs->lpVtbl->Release(hs);
    ds->lpVtbl->Release(ds);
    gs->lpVtbl->Release(gs);
    ps->lpVtbl->Release(ps);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("tess_clip: ok\n");
    return 0;
}
