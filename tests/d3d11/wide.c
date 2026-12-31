/* R32G32B32 textures, which Tezhip holds in RGBA32 images while the
 * CPU's side keeps 12-byte texels. A 4 x 4 texture's texels each hold a value of their own:
 * - made with initial data (rows padded past their 48 bytes), it reads back (x, y, z, 1) through a shader resource view;
 * - an UpdateSubresource of a box, a DYNAMIC texture's WRITE_DISCARD map and a staging texture copied in each land;
 * - a staging texture copied from it maps as 12-byte texels, its rows RowPitch apart;
 * - a TYPELESS texture reads through an R32G32B32_UINT view;
 * - CheckFormatSupport offers sampling and not rendering, and a render target is refused. */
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
#define SIDE 4

static const char *directory = "tests/d3d11";
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/wide.%s.dxbc", directory, name);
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

/* Texel (x, y)'s three words for generation `g`. */
static void texel(unsigned g, int x, int y, float out[3]) {
    for (int k = 0; k < 3; ++k) out[k] = (float)(g * 1000 + y * 100 + x * 10 + k);
}

/* Rows of `g`'s texels `pitch` bytes apart (12 a texel). */
static void fill(unsigned g, unsigned char *rows, unsigned pitch) {
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x) texel(g, x, y, (float *)(rows + y * pitch + x * 12));
}

static ID3D11Texture2D *texture(DXGI_FORMAT format, D3D11_USAGE usage, UINT bind, UINT cpu, const void *data, UINT pitch) {
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, format, {1, 0}, usage, bind, cpu, 0};
    D3D11_SUBRESOURCE_DATA initial = {data, pitch, 0};
    ID3D11Texture2D *t = NULL;
    return d->lpVtbl->CreateTexture2D(d, &td, data ? &initial : NULL, &t) == S_OK ? t : NULL;
}

/* Draws `ps` reading `srv` (at slot `slot`) into a 4 x 4 target of `format`, and answers its texels. */
static int draw(ID3D11PixelShader *ps, ID3D11ShaderResourceView *srv, UINT slot, DXGI_FORMAT format, unsigned out[SIDE][SIDE][4]) {
    ID3D11Texture2D *target = texture(format, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, NULL, 0);
    ID3D11Texture2D *staging = texture(format, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, NULL, 0);
    EXPECT(target && staging);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->PSSetShaderResources(ctx, slot, 1, &srv);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ID3D11ShaderResourceView *none = NULL;
    ctx->lpVtbl->PSSetShaderResources(ctx, slot, 1, &none);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 0, NULL, NULL);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    for (int y = 0; y < SIDE; ++y) memcpy(out[y], (const unsigned char *)mapped.pData + y * mapped.RowPitch, SIDE * 16);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    return 0;
}

/* Whether a float texture of generation `g` (texels at `x0`.. in the box generation `boxed`, -1 for none) read back. */
static int check_floats(ID3D11PixelShader *ps, ID3D11Texture2D *t, unsigned g, int boxed) {
    ID3D11ShaderResourceView *srv = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)t, NULL, &srv) == S_OK);
    unsigned out[SIDE][SIDE][4];
    if (draw(ps, srv, 0, DXGI_FORMAT_R32G32B32A32_FLOAT, out)) return 1;
    srv->lpVtbl->Release(srv);
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x) {
            float want[3];
            texel(boxed >= 0 && x >= 1 && x < 3 && y >= 1 && y < 3 ? (unsigned)boxed : g, x, y, want);
            const float *got = (const float *)out[y][x];
            if (memcmp(got, want, 12) || got[3] != 1.0f) {
                fprintf(stderr, "texel (%d, %d): %g %g %g %g, expected %g %g %g 1\n", x, y, got[0], got[1], got[2], got[3], want[0], want[1], want[2]);
                return 1;
            }
        }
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
    ID3D11PixelShader *ps_float = NULL, *ps_uint = NULL;
    code = load("ps_float", &n);
    EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps_float) == S_OK);
    free(code);
    code = load("ps_uint", &n);
    EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps_uint) == S_OK);
    free(code);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);

    /* What is offered. */
    UINT support = 0;
    EXPECT(d->lpVtbl->CheckFormatSupport(d, DXGI_FORMAT_R32G32B32_FLOAT, &support) == S_OK);
    EXPECT((support & D3D11_FORMAT_SUPPORT_TEXTURE2D) && (support & D3D11_FORMAT_SUPPORT_SHADER_LOAD) &&
           (support & D3D11_FORMAT_SUPPORT_CPU_LOCKABLE) && !(support & D3D11_FORMAT_SUPPORT_RENDER_TARGET) &&
           (support & D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER));
    EXPECT(!texture(DXGI_FORMAT_R32G32B32_FLOAT, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, NULL, 0));

    /* Initial data, rows 64 bytes apart. */
    unsigned char rows[SIDE * 64];
    memset(rows, 0xcd, sizeof(rows));
    fill(1, rows, 64);
    ID3D11Texture2D *t = texture(DXGI_FORMAT_R32G32B32_FLOAT, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, rows, 64);
    EXPECT(t);
    if (check_floats(ps_float, t, 1, -1)) return 1;

    /* An update of texels (1, 1) to (2, 2), rows 24 bytes apart. */
    unsigned char boxed[2 * 24];
    for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) texel(2, x + 1, y + 1, (float *)(boxed + y * 24 + x * 12));
    D3D11_BOX box = {1, 1, 0, 3, 3, 1};
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)t, 0, &box, boxed, 24, 0);
    if (check_floats(ps_float, t, 1, 2)) return 1;

    /* A staging copy maps as 12-byte texels. */
    ID3D11Texture2D *staging = texture(DXGI_FORMAT_R32G32B32_FLOAT, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE, NULL, 0);
    EXPECT(staging);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)t);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ_WRITE, 0, &mapped) == S_OK);
    EXPECT(mapped.RowPitch >= SIDE * 12);
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x) {
            float want[3];
            texel(x >= 1 && x < 3 && y >= 1 && y < 3 ? 2 : 1, x, y, want);
            EXPECT(!memcmp((const unsigned char *)mapped.pData + y * mapped.RowPitch + x * 12, want, 12));
        }
    /* The CPU writes the staging texture, which then copies into a second texture. */
    fill(3, (unsigned char *)mapped.pData, mapped.RowPitch);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    ID3D11Texture2D *second = texture(DXGI_FORMAT_R32G32B32_FLOAT, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, NULL, 0);
    EXPECT(second);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)second, (ID3D11Resource *)staging);
    if (check_floats(ps_float, second, 3, -1)) return 1;

    /* A DYNAMIC texture's WRITE_DISCARD map. */
    ID3D11Texture2D *dynamic = texture(DXGI_FORMAT_R32G32B32_FLOAT, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE,
        NULL, 0);
    EXPECT(dynamic);
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)dynamic, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
    fill(4, (unsigned char *)mapped.pData, mapped.RowPitch);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)dynamic, 0);
    if (check_floats(ps_float, dynamic, 4, -1)) return 1;

    /* A TYPELESS texture through an R32G32B32_UINT view. */
    unsigned words[SIDE][SIDE][3];
    for (int y = 0; y < SIDE; ++y) for (int x = 0; x < SIDE; ++x) for (int k = 0; k < 3; ++k) words[y][x][k] = 0x80000000u + (unsigned)(y * 64 + x * 4 + k);
    ID3D11Texture2D *typeless = texture(DXGI_FORMAT_R32G32B32_TYPELESS, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, words, SIDE * 12);
    EXPECT(typeless);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd;
    memset(&sd, 0, sizeof(sd));
    sd.Format = DXGI_FORMAT_R32G32B32_UINT;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    ID3D11ShaderResourceView *uint_view = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)typeless, &sd, &uint_view) == S_OK);
    unsigned out[SIDE][SIDE][4];
    if (draw(ps_uint, uint_view, 1, DXGI_FORMAT_R32G32B32A32_UINT, out)) return 1;
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x) EXPECT(!memcmp(out[y][x], words[y][x], 12) && out[y][x][3] == 1);
    uint_view->lpVtbl->Release(uint_view);

    typeless->lpVtbl->Release(typeless);
    dynamic->lpVtbl->Release(dynamic);
    second->lpVtbl->Release(second);
    staging->lpVtbl->Release(staging);
    t->lpVtbl->Release(t);
    ctx->lpVtbl->ClearState(ctx);
    ps_float->lpVtbl->Release(ps_float);
    ps_uint->lpVtbl->Release(ps_uint);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("wide: ok\n");
    return 0;
}
