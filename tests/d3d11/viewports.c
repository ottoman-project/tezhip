/* A viewport index past the viewports set: D3D11 draws a
 * primitive whose SV_ViewportArrayIndex is at or past the number of viewports set in viewport 0, and its pixel stage
 * reads 0. An 8 x 4 R32_UINT target, two 4 x 4 viewports side by side; the pixel stage stores the index it reads plus
 * one, so 0 is a texel no draw reached:
 * - two viewports set, index 1: the right half reads 2;
 * - one viewport set, index 1: the left half reads 1 (viewport 0, index 0);
 * - two viewports again, the same objects bound: the right half reads 2 (the pipeline follows the count);
 * - two viewports set, index 7: the left half reads 1. */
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

static const char *directory = "tests/d3d11";
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
static ID3D11Texture2D *target, *staging;
static ID3D11RenderTargetView *rtv;
static ID3D11Buffer *cb;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/viewports.%s.dxbc", directory, name);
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

/* Draws with `count` viewports set and index `index`, and answers the left and right halves' middle texels. */
static int draw(UINT count, unsigned index, unsigned halves[2]) {
    const D3D11_VIEWPORT viewports[2] = {{0, 0, 4, 4, 0, 1}, {4, 0, 4, 4, 0, 1}};
    const unsigned constants[4] = {index, 0, 0, 0};
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)cb, 0, NULL, constants, 0, 0);
    const UINT zero[4] = {0, 0, 0, 0};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, (const float *)zero);
    ctx->lpVtbl->RSSetViewports(ctx, count, viewports);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const unsigned *row = (const unsigned *)((const unsigned char *)mapped.pData + 2 * mapped.RowPitch);
    halves[0] = row[2];
    halves[1] = row[6];
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t n = 0;
    void *code = load("vs_main", &n);
    ID3D11VertexShader *vs = NULL;
    EXPECT(code && d->lpVtbl->CreateVertexShader(d, code, n, NULL, &vs) == S_OK);
    free(code);
    code = load("gs_main", &n);
    ID3D11GeometryShader *gs = NULL;
    const HRESULT made = code ? d->lpVtbl->CreateGeometryShader(d, code, n, NULL, &gs) : E_FAIL;
    free(code);
#ifdef __APPLE__
    /* MoltenVK has no geometry stages, so its draws would be refused. */
    (void)made;
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    if (route && !strcmp(route, "vulkan")) { printf("viewports: no geometry stages\n"); return 0; }
#endif
    EXPECT(made == S_OK);
    code = load("ps_main", &n);
    ID3D11PixelShader *ps = NULL;
    EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps) == S_OK);
    free(code);
    D3D11_BUFFER_DESC bd = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &cb) == S_OK);
    D3D11_TEXTURE2D_DESC td = {8, 4, 1, 1, DXGI_FORMAT_R32_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->GSSetShader(ctx, gs, NULL, 0);
    ctx->lpVtbl->GSSetConstantBuffers(ctx, 0, 1, &cb);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);

    unsigned halves[2];
    if (draw(2, 1, halves)) return 1;
    EXPECT(halves[0] == 0 && halves[1] == 2);
    if (draw(1, 1, halves)) return 1;
    if (halves[0] != 1 || halves[1] != 0) { fprintf(stderr, "one viewport, index 1: %u %u, expected 1 0\n", halves[0], halves[1]); return 1; }
    if (draw(2, 1, halves)) return 1;
    EXPECT(halves[0] == 0 && halves[1] == 2);
    if (draw(2, 7, halves)) return 1;
    if (halves[0] != 1 || halves[1] != 0) { fprintf(stderr, "two viewports, index 7: %u %u, expected 1 0\n", halves[0], halves[1]); return 1; }

    ctx->lpVtbl->ClearState(ctx);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    cb->lpVtbl->Release(cb);
    ps->lpVtbl->Release(ps);
    gs->lpVtbl->Release(gs);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("viewports: ok\n");
    return 0;
}
