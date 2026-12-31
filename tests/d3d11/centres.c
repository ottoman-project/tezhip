/* SV_Position in pixel shaders that run once a sample (centres.hlsl): over a triangle covering
 * an 8x8 R32G32B32A32_FLOAT target of 4 samples, resolved, each shader reads SV_SampleIndex and writes
 * |frac(position.xy) - 0.5| and the sample index. Every pixel is checked:
 * - a plain position reads the pixel's centre (0, 0), as Direct3D gives it, where Metal gives the sample's;
 * - a centroid position too (every sample covered);
 * - a sample-interpolated position reads its sample's: the standard pattern's offsets average 0.25 in x and y;
 * - the sample index averages 1.5 (each sample shaded). */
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
static ID3D11Texture2D *target, *resolved, *staging;
static ID3D11RenderTargetView *rtv;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/centres.%s.dxbc", directory, name);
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

static int draw(ID3D11PixelShader *ps, const char *check, float offset) {
    const float clear[4] = {0, 0, 0, 0};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->ResolveSubresource(ctx, (ID3D11Resource *)resolved, 0, (ID3D11Resource *)target, 0, DXGI_FORMAT_R32G32B32A32_FLOAT);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)resolved);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const float want[4] = {offset, offset, 1.5f, 1};
    int status = 0;
    for (unsigned row = 0; row < SIDE && !status; row++)
        for (unsigned column = 0; column < SIDE; column++) {
            const float *p = (const float *)((const char *)mapped.pData + row * mapped.RowPitch) + 4 * column;
            int wrong = 0;
            for (int c = 0; c < 4; c++) if (p[c] < want[c] - 1e-4f || p[c] > want[c] + 1e-4f) wrong = 1;
            if (wrong) {
                fprintf(stderr, "%s: pixel (%u, %u) is (%g, %g, %g, %g), expected (%g, %g, %g, %g)\n", check, column, row, p[0], p[1], p[2], p[3],
                        want[0], want[1], want[2], want[3]);
                status = 1;
                break;
            }
        }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    return status;
}

int main(int argc, char **argv) {
    directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    const char *names[4] = {"vs_main", "ps_centre", "ps_centroid", "ps_sample"};
    void *code[4];
    size_t sizes[4];
    for (int i = 0; i < 4; i++) EXPECT((code[i] = load(names[i], &sizes[i])) != NULL);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps[3] = {NULL, NULL, NULL};
    EXPECT(d->lpVtbl->CreateVertexShader(d, code[0], sizes[0], NULL, &vs) == S_OK);
    for (int i = 0; i < 3; i++) EXPECT(d->lpVtbl->CreatePixelShader(d, code[i + 1], sizes[i + 1], NULL, &ps[i]) == S_OK);
    for (int i = 0; i < 4; i++) free(code[i]);
    D3D11_TEXTURE2D_DESC desc = {.Width = SIDE, .Height = SIDE, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                 .SampleDesc = {4, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &target) == S_OK);
    desc.SampleDesc.Count = 1;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &resolved) == S_OK);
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
    if (draw(ps[0], "centre", 0)) return 1;
    if (draw(ps[1], "centroid", 0)) return 1;
    if (draw(ps[2], "sample", 0.25f)) return 1;
    ctx->lpVtbl->ClearState(ctx);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    resolved->lpVtbl->Release(resolved);
    target->lpVtbl->Release(target);
    vs->lpVtbl->Release(vs);
    for (int i = 0; i < 3; i++) ps[i]->lpVtbl->Release(ps[i]);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("centres: ok\n");
    return 0;
}
