/* Clip and cull distances read as inputs (distances.hlsl), which Rumi's DXBC
 * reader refused: a vertex stage writes two clip distances and a cull distance from its constant buffer (vkd3d packs them
 * on one register, xy and z), over one triangle covering the 8x8 RGBA32F target, and a pixel stage writes the three it
 * reads. Every pixel is checked: (clip.x, clip.y, cull, 1) where drawn, zero where not.
 * - Without a geometry stage: (0.25, 0.5) and 0.75 read back; a negative clip distance draws nothing, as does a negative
 *   cull distance (every vertex's).
 * - Metal: a pass-through geometry stage copying its whole vertex (reading the distances as inputs) reads back the same
 *   and still clips and culls by them; one writing (clip.y, 1) and twice the cull distance reads back those, draws where
 *   the vertex stage's first clip distance alone is negative, and clips where its second is.
 * Host Vulkan: without a geometry stage (MoltenVK has none), the cull distance read from beside its kept flags (MoltenVK
 * has no cull distances either). */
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
static ID3D11Buffer *cb;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/distances.%s.dxbc", directory, name);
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

/* Draws with distances (x, y) and `cull` and checks every pixel is `expected`, or zero when it is NULL. */
static int draw(const char *check, float x, float y, float cull, const float *expected) {
    const float constants[4] = {x, y, cull, 0};
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)cb, 0, NULL, constants, 0, 0);
    const float clear[4] = {0, 0, 0, 0};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const float none[4] = {0, 0, 0, 0};
    const float *want = expected ? expected : none;
    int status = 0;
    for (unsigned row = 0; row < SIDE && !status; row++)
        for (unsigned column = 0; column < SIDE; column++) {
            const float *p = (const float *)((const char *)mapped.pData + row * mapped.RowPitch) + 4 * column;
            if (memcmp(p, want, 4 * sizeof(float)) != 0) {
                fprintf(stderr, "%s: pixel (%u, %u) is (%g, %g, %g, %g), expected (%g, %g, %g, %g)\n", check, column, row, p[0], p[1], p[2],
                        p[3], want[0], want[1], want[2], want[3]);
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
    const int metal = !route || strcmp(route, "vulkan") != 0;
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    const char *names[4] = {"vs_main", "gs_pass", "gs_swap", "ps_read"};
    void *code[4];
    size_t sizes[4];
    for (int i = 0; i < 4; i++) EXPECT((code[i] = load(names[i], &sizes[i])) != NULL);
    ID3D11VertexShader *vs = NULL;
    ID3D11GeometryShader *pass = NULL, *swap = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, code[0], sizes[0], NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreateGeometryShader(d, code[1], sizes[1], NULL, &pass) == S_OK);
    EXPECT(d->lpVtbl->CreateGeometryShader(d, code[2], sizes[2], NULL, &swap) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, code[3], sizes[3], NULL, &ps) == S_OK);
    for (int i = 0; i < 4; i++) free(code[i]);

    D3D11_TEXTURE2D_DESC desc = {.Width = SIDE, .Height = SIDE, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &target) == S_OK);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &staging) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    D3D11_BUFFER_DESC bd = {.ByteWidth = 16, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_CONSTANT_BUFFER};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &cb) == S_OK);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->VSSetConstantBuffers(ctx, 0, 1, &cb);

    const float read[4] = {0.25f, 0.5f, 0.75f, 1}, swapped[4] = {0.5f, 1, 1.5f, 1}, first_negative[4] = {1, 1, 1.5f, 1};
    if (metal) {
        if (draw("vertex stage", 0.25f, 0.5f, 0.75f, read)) return 1;
        if (draw("vertex stage, negative clip distance", 0.25f, -1, 0.75f, NULL)) return 1;
        if (draw("vertex stage, negative cull distance", 0.25f, 0.5f, -1, NULL)) return 1;
        ctx->lpVtbl->GSSetShader(ctx, pass, NULL, 0);
        if (draw("pass-through", 0.25f, 0.5f, 0.75f, read)) return 1;
        if (draw("pass-through, negative clip distance", -1, 0.5f, 0.75f, NULL)) return 1;
        if (draw("pass-through, negative cull distance", 0.25f, 0.5f, -1, NULL)) return 1;
        ctx->lpVtbl->GSSetShader(ctx, swap, NULL, 0);
        if (draw("swapping", 0.25f, 0.5f, 0.75f, swapped)) return 1;
        if (draw("swapping, first clip distance negative", -1, 1, 0.75f, first_negative)) return 1;
        if (draw("swapping, second clip distance negative", 1, -1, 0.75f, NULL)) return 1;
        if (draw("swapping, negative cull distance", 0.25f, 0.5f, -0.5f, NULL)) return 1;
        ctx->lpVtbl->GSSetShader(ctx, NULL, NULL, 0);
    } else {
        if (draw("vertex stage", 0.25f, 0.5f, 0.75f, read)) return 1;
        if (draw("vertex stage, negative clip distance", 0.25f, -1, 0.75f, NULL)) return 1;
        if (draw("vertex stage, negative cull distance", 0.25f, 0.5f, -1, NULL)) return 1;
    }

    ctx->lpVtbl->ClearState(ctx);
    cb->lpVtbl->Release(cb);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    vs->lpVtbl->Release(vs);
    pass->lpVtbl->Release(pass);
    swap->lpVtbl->Release(swap);
    ps->lpVtbl->Release(ps);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("distances: ok\n");
    return 0;
}
