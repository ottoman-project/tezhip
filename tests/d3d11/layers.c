/* Vertex and domain stages choosing a layer or a viewport (D3D11.3's VPAndRTArrayIndexFromAnyShaderFeedingRasterizer,
 * OPTIONS3), on Metal at 11_0:
 * - a vertex stage writing SV_RenderTargetArrayIndex 1 draws into the second layer of a two-layer target alone;
 * - a domain stage writing it, after a hull stage, does the same through the tessellation path;
 * - a vertex stage writing SV_ViewportArrayIndex 1 draws in the second of two viewports alone (the right half).
 * Host Vulkan answers OPTIONS3 with 0 and refuses such vertex shaders. Shaders: layers.sh. */
#include <tezhip/d3d11.h>
#include <stdint.h>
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
#define SIDE 4
#define GREEN 0xff00ff00u
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

static const char *directory = "tests/d3d11";
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/layers.%s.dxbc", directory, name);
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

/* Layer `layer` of `texture` (width w), through `staging`: how many texels are green in columns [from, to). */
static int green_in(ID3D11Texture2D *texture, ID3D11Texture2D *staging, unsigned layer, unsigned w, unsigned from, unsigned to) {
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)texture);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, layer, D3D11_MAP_READ, 0, &mapped) != S_OK) return -1;
    int green = 0;
    for (unsigned y = 0; y < SIDE; y++)
        for (unsigned x = from; x < to && x < w; x++)
            if (((const uint32_t *)((const uint8_t *)mapped.pData + y * mapped.RowPitch))[x] == GREEN) green++;
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, layer);
    return green;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D11_TARGET");
#if defined(__linux__) || defined(HOST_LINUX)
    const int native = 1;
    (void)where;
#else
    const int native = !where || strcmp(where, "vulkan");    /* Metal; MoltenVK has none */
#endif
    const D3D_FEATURE_LEVEL level = native ? D3D_FEATURE_LEVEL_11_0 : TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    D3D11_FEATURE_DATA_D3D11_OPTIONS3 options3;
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS3, &options3, sizeof(options3)) == S_OK);
    EXPECT(!options3.VPAndRTArrayIndexFromAnyShaderFeedingRasterizer == !native);

    const char *names[6] = {"vs_layer", "vs_viewport", "vs_patch", "hs_main", "ds_layer", "ps_main"};
    size_t sizes[6];
    void *codes[6];
    for (int k = 0; k < 6; k++) EXPECT((codes[k] = load(names[k], &sizes[k])));
    ID3D11VertexShader *vs_layer = NULL, *vs_viewport = NULL, *vs_patch = NULL;
    if (!native) {
        EXPECT(d->lpVtbl->CreateVertexShader(d, codes[0], sizes[0], NULL, &vs_layer) == E_INVALIDARG && !vs_layer);
        for (int k = 0; k < 6; k++) free(codes[k]);
        ctx->lpVtbl->Release(ctx);
        EXPECT(d->lpVtbl->Release(d) == 0);
        printf("layers: none on host Vulkan\n");
        return 0;
    }
    ID3D11HullShader *hs = NULL;
    ID3D11DomainShader *ds = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, codes[0], sizes[0], NULL, &vs_layer) == S_OK);
    EXPECT(d->lpVtbl->CreateVertexShader(d, codes[1], sizes[1], NULL, &vs_viewport) == S_OK);
    EXPECT(d->lpVtbl->CreateVertexShader(d, codes[2], sizes[2], NULL, &vs_patch) == S_OK);
    EXPECT(d->lpVtbl->CreateHullShader(d, codes[3], sizes[3], NULL, &hs) == S_OK);
    EXPECT(d->lpVtbl->CreateDomainShader(d, codes[4], sizes[4], NULL, &ds) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[5], sizes[5], NULL, &ps) == S_OK);

    const uint32_t choice[4] = {1, 1, 0, 0};
    D3D11_BUFFER_DESC cd = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA cdata = {choice, 0, 0};
    ID3D11Buffer *cb = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &cd, &cdata, &cb) == S_OK);
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    ID3D11RasterizerState *raster = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rd, &raster) == S_OK);
    ctx->lpVtbl->RSSetState(ctx, raster);
    ctx->lpVtbl->VSSetConstantBuffers(ctx, 0, 1, &cb);
    ctx->lpVtbl->DSSetConstantBuffers(ctx, 0, 1, &cb);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);

    /* Two layers of 4 x 4. */
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 2, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *layered = NULL, *layered_staging = NULL;
    ID3D11RenderTargetView *layered_rtv = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &layered) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)layered, NULL, &layered_rtv) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &layered_staging) == S_OK);
    const float black[4] = {0, 0, 0, 0};
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &layered_rtv, NULL);

    int wrong = 0;
    /* The vertex stage's layer. */
    ctx->lpVtbl->ClearRenderTargetView(ctx, layered_rtv, black);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs_layer, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    int first = green_in(layered, layered_staging, 0, SIDE, 0, SIDE), second = green_in(layered, layered_staging, 1, SIDE, 0, SIDE);
    printf("layers: vertex stage, layer 0 %d green, layer 1 %d\n", first, second);
    if (first != 0 || second != SIDE * SIDE) wrong++;

    /* The domain stage's layer. */
    ctx->lpVtbl->ClearRenderTargetView(ctx, layered_rtv, black);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
    ctx->lpVtbl->VSSetShader(ctx, vs_patch, NULL, 0);
    ctx->lpVtbl->HSSetShader(ctx, hs, NULL, 0);
    ctx->lpVtbl->DSSetShader(ctx, ds, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    first = green_in(layered, layered_staging, 0, SIDE, 0, SIDE);
    second = green_in(layered, layered_staging, 1, SIDE, 0, SIDE);
    printf("layers: domain stage, layer 0 %d green, layer 1 %d\n", first, second);
    if (first != 0 || second != SIDE * SIDE) wrong++;
    ctx->lpVtbl->HSSetShader(ctx, NULL, NULL, 0);
    ctx->lpVtbl->DSSetShader(ctx, NULL, NULL, 0);

    /* The vertex stage's viewport: two halves of an 8 x 4 target. */
    D3D11_TEXTURE2D_DESC wd = {2 * SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *wide = NULL, *wide_staging = NULL;
    ID3D11RenderTargetView *wide_rtv = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &wd, NULL, &wide) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)wide, NULL, &wide_rtv) == S_OK);
    wd.Usage = D3D11_USAGE_STAGING;
    wd.BindFlags = 0;
    wd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &wd, NULL, &wide_staging) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &wide_rtv, NULL);
    ctx->lpVtbl->ClearRenderTargetView(ctx, wide_rtv, black);
    D3D11_VIEWPORT halves[2] = {{0, 0, SIDE, SIDE, 0, 1}, {SIDE, 0, SIDE, SIDE, 0, 1}};
    ctx->lpVtbl->RSSetViewports(ctx, 2, halves);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs_viewport, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    int left = green_in(wide, wide_staging, 0, 2 * SIDE, 0, SIDE), right = green_in(wide, wide_staging, 0, 2 * SIDE, SIDE, 2 * SIDE);
    printf("layers: vertex stage's viewport, left %d green, right %d\n", left, right);
    if (left != 0 || right != SIDE * SIDE) wrong++;
    EXPECT(wrong == 0);

    ctx->lpVtbl->ClearState(ctx);
    wide_rtv->lpVtbl->Release(wide_rtv);
    wide->lpVtbl->Release(wide);
    wide_staging->lpVtbl->Release(wide_staging);
    layered_rtv->lpVtbl->Release(layered_rtv);
    layered->lpVtbl->Release(layered);
    layered_staging->lpVtbl->Release(layered_staging);
    raster->lpVtbl->Release(raster);
    cb->lpVtbl->Release(cb);
    vs_layer->lpVtbl->Release(vs_layer);
    vs_viewport->lpVtbl->Release(vs_viewport);
    vs_patch->lpVtbl->Release(vs_patch);
    hs->lpVtbl->Release(hs);
    ds->lpVtbl->Release(ds);
    ps->lpVtbl->Release(ps);
    for (int k = 0; k < 6; k++) free(codes[k]);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("layers: ok\n");
    return 0;
}
