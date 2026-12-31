/* R11G11B10_FLOAT and R10G10B10A2_UINT vertex formats, which Tezhip's
 * Metal vertex stages fetch themselves (Metal has no R10G10B10A2_UINT vertex format). A full-target triangle's vertices
 * carry an R11G11B10_FLOAT and an R10G10B10A2_UINT input, which reach two targets unchanged:
 * - 11- and 10-bit floats: 1.0, 2.5 and 0.5; then 65024 (the largest), 0.015625 + 1/1024 steps, and a denormal;
 * - 10-bit words 1023, 512, 7 and the 2-bit 3;
 * - CheckFormatSupport answers both as vertex buffer formats.
 * Host Vulkan's vertex stages read attributes as the host fetches them: MoltenVK does not, where both stay refused
 * (E_INVALIDARG). */
#include <tezhip/d3d11.h>
#include <math.h>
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

static const char *directory = "tests/d3d11";
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/packed.%s.dxbc", directory, name);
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

/* A small float's bits: `mantissa` bits of mantissa below a 5-bit exponent of bias 15 (11-bit: 6, 10-bit: 5). */
static unsigned small_float(unsigned exponent, unsigned fraction, unsigned mantissa) { return (exponent << mantissa) | fraction; }

struct vertex { float x, y; unsigned floats, uints; };

static ID3D11Texture2D *texture(DXGI_FORMAT format, D3D11_USAGE usage, UINT bind, UINT cpu) {
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, format, {1, 0}, usage, bind, cpu, 0};
    ID3D11Texture2D *t = NULL;
    return d->lpVtbl->CreateTexture2D(d, &td, NULL, &t) == S_OK ? t : NULL;
}

/* The middle texel of `target`'s 16 bytes. */
static int read_texel(ID3D11Texture2D *target, DXGI_FORMAT format, unsigned out[4]) {
    ID3D11Texture2D *staging = texture(format, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ);
    EXPECT(staging);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    memcpy(out, (const unsigned char *)mapped.pData + (SIDE / 2) * mapped.RowPitch + (SIDE / 2) * 16, 16);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    staging->lpVtbl->Release(staging);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D11_TARGET");
#ifdef __APPLE__
    const int fetched = !where || strcmp(where, "vulkan");
#else
    const int fetched = 1;
    (void)where;
#endif
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t n = 0;
    void *vs_code = load("vs_main", &n);
    EXPECT(vs_code);
    size_t vs_size = n;
    ID3D11VertexShader *vs = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    void *code = load("ps_main", &n);
    ID3D11PixelShader *ps = NULL;
    EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps) == S_OK);
    free(code);

    const D3D11_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"FLOATS", 0, DXGI_FORMAT_R11G11B10_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"UINTS", 0, DXGI_FORMAT_R10G10B10A2_UINT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    UINT support[2] = {0, 0};
    EXPECT(d->lpVtbl->CheckFormatSupport(d, DXGI_FORMAT_R11G11B10_FLOAT, &support[0]) == S_OK);
    EXPECT(d->lpVtbl->CheckFormatSupport(d, DXGI_FORMAT_R10G10B10A2_UINT, &support[1]) == S_OK);
    ID3D11InputLayout *layout = NULL;
    HRESULT made = d->lpVtbl->CreateInputLayout(d, elements, 3, vs_code, vs_size, &layout);
    if (!fetched) {
        EXPECT(made == E_INVALIDARG && !layout);
        EXPECT(!(support[0] & D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER) && !(support[1] & D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER));
        ps->lpVtbl->Release(ps);
        vs->lpVtbl->Release(vs);
        free(vs_code);
        ctx->lpVtbl->Release(ctx);
        EXPECT(d->lpVtbl->Release(d) == 0);
        printf("packed: refused on host Vulkan\n");
        return 0;
    }
    EXPECT(made == S_OK && layout);
    EXPECT((support[0] & D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER) && (support[1] & D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER));
    free(vs_code);

    ID3D11Texture2D *floats = texture(DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0);
    ID3D11Texture2D *uints = texture(DXGI_FORMAT_R32G32B32A32_UINT, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0);
    EXPECT(floats && uints);
    ID3D11RenderTargetView *rtvs[2] = {NULL, NULL};
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)floats, NULL, &rtvs[0]) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)uints, NULL, &rtvs[1]) == S_OK);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 2, rtvs, NULL);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);

    /* Two sets of values: (1.0, 2.5, 0.5) with (1023, 512, 7, 3); then (65024, 0.015625 + 1/1024 steps, a 10-bit denormal)
     * with (0, 1, 2, 1). */
    const unsigned packed_floats[2] = {
        small_float(15, 0, 6) | (small_float(16, 16, 6) << 11) | (small_float(14, 0, 5) << 22),
        small_float(30, 63, 6) | (small_float(9, 1, 6) << 11) | (small_float(0, 1, 5) << 22),
    };
    const float expected[2][3] = {{1.0f, 2.5f, 0.5f}, {65024.0f, 0.015625f * (1.0f + 1.0f / 64.0f), ldexpf(1.0f, -14) / 32.0f}};
    const unsigned packed_uints[2] = {1023u | (512u << 10) | (7u << 20) | (3u << 30), 0u | (1u << 10) | (2u << 20) | (1u << 30)};
    const unsigned expected_uints[2][4] = {{1023, 512, 7, 3}, {0, 1, 2, 1}};
    for (int set = 0; set < 2; ++set) {
        const struct vertex vertices[3] = {{-1, 1, packed_floats[set], packed_uints[set]}, {3, 1, packed_floats[set], packed_uints[set]},
            {-1, -3, packed_floats[set], packed_uints[set]}};
        D3D11_BUFFER_DESC bd = {sizeof(vertices), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
        D3D11_SUBRESOURCE_DATA data = {vertices, 0, 0};
        ID3D11Buffer *vb = NULL;
        EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &data, &vb) == S_OK);
        UINT stride = sizeof(struct vertex), offset = 0;
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &stride, &offset);
        const float zero[4] = {0, 0, 0, 0};
        ctx->lpVtbl->ClearRenderTargetView(ctx, rtvs[0], zero);
        ctx->lpVtbl->ClearRenderTargetView(ctx, rtvs[1], zero);
        ctx->lpVtbl->Draw(ctx, 3, 0);
        unsigned got[4];
        if (read_texel(floats, DXGI_FORMAT_R32G32B32A32_FLOAT, got)) return 1;
        const float *f = (const float *)got;
        if (f[0] != expected[set][0] || f[1] != expected[set][1] || f[2] != expected[set][2] || f[3] != 1.0f) {
            fprintf(stderr, "set %d floats: %g %g %g %g, expected %g %g %g 1\n", set, f[0], f[1], f[2], f[3], expected[set][0], expected[set][1],
                expected[set][2]);
            return 1;
        }
        if (read_texel(uints, DXGI_FORMAT_R32G32B32A32_UINT, got)) return 1;
        EXPECT(!memcmp(got, expected_uints[set], 16));
        vb->lpVtbl->Release(vb);
    }

    ctx->lpVtbl->ClearState(ctx);
    rtvs[0]->lpVtbl->Release(rtvs[0]);
    rtvs[1]->lpVtbl->Release(rtvs[1]);
    floats->lpVtbl->Release(floats);
    uints->lpVtbl->Release(uints);
    layout->lpVtbl->Release(layout);
    ps->lpVtbl->Release(ps);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("packed: ok\n");
    return 0;
}
