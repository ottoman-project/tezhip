/* A geometry stage writing SV_PrimitiveID (primitive_ids.hlsl), which Rumi's DXBC reader
 * refused: two triangles over the 8x8 R32_FLOAT target, the upper left and the lower right, each written by the geometry
 * stage with the primitive id 10 + 2 x its input's, which the pixel stage writes. Metal alone (host Vulkan has no
 * geometry stage). */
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

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/primitive_ids.%s.dxbc", directory, name);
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

int main(int argc, char **argv) {
    directory = argc > 1 ? argv[1] : "tests/d3d11";
    const char *route = getenv("TEZHIP_D3D11_TARGET");
#if !defined(__linux__) && !defined(HOST_LINUX)    /* MoltenVK has no geometry stage. */
    if (route && strcmp(route, "vulkan") == 0) {
        printf("primitive_ids: host Vulkan has no geometry stage\n");
        return 0;
    }
#else
    (void)route;
#endif
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    const char *names[3] = {"vs_main", "gs_main", "ps_main"};
    void *code[3];
    size_t sizes[3];
    for (int i = 0; i < 3; i++) EXPECT((code[i] = load(names[i], &sizes[i])) != NULL);
    ID3D11VertexShader *vs = NULL;
    ID3D11GeometryShader *gs = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, code[0], sizes[0], NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreateGeometryShader(d, code[1], sizes[1], NULL, &gs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, code[2], sizes[2], NULL, &ps) == S_OK);
    for (int i = 0; i < 3; i++) free(code[i]);
    D3D11_TEXTURE2D_DESC desc = {.Width = SIDE, .Height = SIDE, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32_FLOAT,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &target) == S_OK);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &staging) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->GSSetShader(ctx, gs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    const float clear[4] = {0, 0, 0, 0};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
    ctx->lpVtbl->Draw(ctx, 6, 0);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    int status = 0;
    for (unsigned row = 0; row < SIDE && !status; row++)
        for (unsigned column = 0; column < SIDE; column++) {
            /* The diagonal runs from the bottom left to the top right: centres above it (column + row < 7, rows from the
             * top) are the first triangle's, below it the second's; the diagonal's own are left. */
            if (row + column == SIDE - 1) continue;
            const float got = ((const float *)((const char *)mapped.pData + row * mapped.RowPitch))[column];
            const float expected = row + column < SIDE - 1 ? 10.0f : 12.0f;
            if (got != expected) {
                fprintf(stderr, "pixel (%u, %u) is %g, expected %g\n", column, row, got, expected);
                status = 1;
                break;
            }
        }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    if (status) return 1;
    ctx->lpVtbl->ClearState(ctx);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    vs->lpVtbl->Release(vs);
    gs->lpVtbl->Release(gs);
    ps->lpVtbl->Release(ps);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("primitive_ids: ok\n");
    return 0;
}
