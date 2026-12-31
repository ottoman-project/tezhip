/* Rasterizer-ordered views and typed UAV loads of formats other than R32's (D3D11.3's OPTIONS2): one
 * draw of 200 instances, each covering a 64 x 64 viewport with no targets and folding its number into every pixel of two
 * ordered textures (R32_UINT, and R8G8B8A8_UINT read through a typed load) by an operation whose result depends on the
 * order. Every pixel is what folding the numbers in instance order gives, with pixel shaders that access the views in a
 * straight line, inside branches, and after a return some fragments take.
 * Devices without them (MoltenVK's) report neither. Argument: the directory holding ordered.*.dxbc (ordered.sh). */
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
#define SIDE 64
#define INSTANCES 200

static const char *directory = "tests/d3d11";

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/ordered.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    rewind(f);
    void *data = malloc(*size);
    if (data && fread(data, 1, *size, f) != *size) { free(data); data = NULL; }
    fclose(f);
    return data;
}

/* What pixel (x, y) holds after every instance, with shader `which` (ordered.hlsl's). */
static void expected(int which, uint32_t x, uint32_t y, uint32_t *folded, uint8_t bytes[4]) {
    *folded = 7;
    for (int c = 0; c < 4; c++) bytes[c] = 9;
    for (uint32_t n = 0; n < INSTANCES; n++) {
        if (which == 1 && (n + x) % 4 == 0) {
            uint32_t work = n;
            for (uint32_t i = 0; i < (x & 7) + 1; i++) work = work * 1664525u + 1013904223u;
            if (work != 1) continue;
        }
        if (which == 2 && (n + y) % 3 == 0) continue;
        *folded = *folded * 3 + n + 1;
        if (which == 1 && !(n & 1)) continue;
        for (uint32_t c = 0; c < 4; c++) bytes[c] = (uint8_t)(bytes[c] * 5 + n + c + 1);
    }
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
#if defined(__linux__) || defined(HOST_LINUX)
    const int native = 1;
#else
    const char *where = getenv("TEZHIP_D3D11_TARGET");
    const int native = !where || strcmp(where, "vulkan");    /* Metal; MoltenVK has none */
#endif
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *ctx = NULL;
    const D3D_FEATURE_LEVEL level = native ? D3D_FEATURE_LEVEL_11_0 : TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    D3D11_FEATURE_DATA_D3D11_OPTIONS2 options;
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS2, &options, sizeof(options)) == S_OK);
    EXPECT(!options.ROVsSupported == !native && !options.TypedUAVLoadAdditionalFormats == !native);
    if (!native) {
        ctx->lpVtbl->Release(ctx);
        EXPECT(d->lpVtbl->Release(d) == 0);
        printf("ordered: none on this host\n");
        return 0;
    }

    size_t size = 0;
    void *code = load("vs_main", &size);
    ID3D11VertexShader *vs = NULL;
    EXPECT(code && d->lpVtbl->CreateVertexShader(d, code, size, NULL, &vs) == S_OK);
    free(code);
    const char *names[3] = {"ps_straight", "ps_branch", "ps_return"};
    ID3D11PixelShader *ps[3] = {NULL, NULL, NULL};
    for (int k = 0; k < 3; k++) {
        code = load(names[k], &size);
        EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps[k]) == S_OK);
        free(code);
    }
    const DXGI_FORMAT formats[2] = {DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R8G8B8A8_UINT};
    ID3D11Texture2D *textures[2], *staging[2];
    ID3D11UnorderedAccessView *views[2];
    for (int k = 0; k < 2; k++) {
        D3D11_TEXTURE2D_DESC desc = {SIDE, SIDE, 1, 1, formats[k], {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
        EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &textures[k]) == S_OK);
        EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)textures[k], NULL, &views[k]) == S_OK);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &staging[k]) == S_OK);
    }
    const D3D11_RASTERIZER_DESC raster = {D3D11_FILL_SOLID, D3D11_CULL_NONE, 0, 0, 0, 0, 1, 0, 0, 0};
    ID3D11RasterizerState *state = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &raster, &state) == S_OK);
    const D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->RSSetState(ctx, state);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->OMSetRenderTargetsAndUnorderedAccessViews(ctx, 0, NULL, NULL, 0, 2, views, NULL);

    int failed = 0;
    for (int k = 0; k < 3; k++) {
        const UINT start[2][4] = {{7, 7, 7, 7}, {9, 9, 9, 9}};
        for (int v = 0; v < 2; v++) ctx->lpVtbl->ClearUnorderedAccessViewUint(ctx, views[v], start[v]);
        ctx->lpVtbl->PSSetShader(ctx, ps[k], NULL, 0);
        ctx->lpVtbl->DrawInstanced(ctx, 3, INSTANCES, 0, 0);
        D3D11_MAPPED_SUBRESOURCE mapped[2];
        for (int v = 0; v < 2; v++) {
            ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging[v], (ID3D11Resource *)textures[v]);
            EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging[v], 0, D3D11_MAP_READ, 0, &mapped[v]) == S_OK);
        }
        int wrong[2] = {0, 0};
        for (uint32_t y = 0; y < SIDE; y++)
            for (uint32_t x = 0; x < SIDE; x++) {
                uint32_t folded;
                uint8_t bytes[4];
                expected(k, x, y, &folded, bytes);
                wrong[0] += ((const uint32_t *)((const uint8_t *)mapped[0].pData + y * mapped[0].RowPitch))[x] != folded;
                wrong[1] += memcmp((const uint8_t *)mapped[1].pData + y * mapped[1].RowPitch + 4 * x, bytes, 4) != 0;
            }
        for (int v = 0; v < 2; v++) ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging[v], 0);
        printf("ordered: %s, wrong pixels %d of R32_UINT and %d of R8G8B8A8_UINT\n", names[k], wrong[0], wrong[1]);
        failed += wrong[0] + wrong[1];
    }
    ctx->lpVtbl->ClearState(ctx);
    for (int v = 0; v < 2; v++) {
        views[v]->lpVtbl->Release(views[v]);
        textures[v]->lpVtbl->Release(textures[v]);
        staging[v]->lpVtbl->Release(staging[v]);
    }
    for (int k = 0; k < 3; k++) ps[k]->lpVtbl->Release(ps[k]);
    vs->lpVtbl->Release(vs);
    state->lpVtbl->Release(state);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0 && !failed);
    printf("ordered: ok\n");
    return 0;
}
