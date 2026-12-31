/* Colour outputs as their targets take them:
 * - A8_UNORM targets (Tezhip makes them R8: Apple GPUs render no A8): the pixel stage's alpha is stored, blending by
 *   the alpha equation (factors reading the destination's alpha, the blend factor's alpha, SRC_ALPHA_SAT as 1) and not
 *   the colour one, and written as the alpha write mask says; beside an RGBA8 target in one draw;
 * - a float output into an integer target, and integer outputs into a float or another integer target: the output's
 *   32 bits are stored (Direct3D's rule; Metal refuses such pipelines unless the stage writes the target's kind). */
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
static ID3D11Buffer *cb;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/kinds.%s.dxbc", directory, name);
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

static ID3D11PixelShader *pixel(const char *name) {
    size_t n = 0;
    void *code = load(name, &n);
    ID3D11PixelShader *ps = NULL;
    if (code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps) != S_OK) ps = NULL;
    free(code);
    return ps;
}

/* A target of `format` (its texture `typeless` when nonzero) with its view, and a staging copy of the texture's. */
struct target {
    ID3D11Texture2D *texture, *staging;
    ID3D11RenderTargetView *rtv;
};

static int make_target(struct target *t, DXGI_FORMAT format, DXGI_FORMAT typeless, DXGI_FORMAT staging) {
    memset(t, 0, sizeof(*t));
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, typeless ? typeless : format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &t->texture) == S_OK);
    D3D11_RENDER_TARGET_VIEW_DESC rd;
    memset(&rd, 0, sizeof(rd));
    rd.Format = format;
    rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)t->texture, &rd, &t->rtv) == S_OK);
    td.Format = staging;
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &t->staging) == S_OK);
    return 0;
}

static void drop_target(struct target *t) {
    t->rtv->lpVtbl->Release(t->rtv);
    t->staging->lpVtbl->Release(t->staging);
    t->texture->lpVtbl->Release(t->texture);
}

/* A target's middle texel's `bytes` bytes. */
static int read_texel(struct target *t, void *out, size_t bytes) {
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)t->staging, (ID3D11Resource *)t->texture);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)t->staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    memcpy(out, (const unsigned char *)mapped.pData + (SIDE / 2) * mapped.RowPitch + (SIDE / 2) * bytes, bytes);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)t->staging, 0);
    return 0;
}

static unsigned alpha_of(struct target *t) {
    unsigned char a = 0xde;
    if (read_texel(t, &a, 1)) return 0xdeadbeef;
    return a;
}

/* A blend state for one target: the colour equation ZERO, ZERO (which an A8 target must not use) and the alpha one
 * given; `mask` its write mask. NULL blend when `enable` is 0 and `mask` all. */
static ID3D11BlendState *blend(BOOL enable, D3D11_BLEND source, D3D11_BLEND destination, UINT8 mask) {
    D3D11_BLEND_DESC bd;
    memset(&bd, 0, sizeof(bd));
    for (int i = 0; i < 8; ++i) {
        bd.RenderTarget[i].BlendEnable = enable;
        bd.RenderTarget[i].SrcBlend = D3D11_BLEND_ZERO;
        bd.RenderTarget[i].DestBlend = D3D11_BLEND_ZERO;
        bd.RenderTarget[i].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[i].SrcBlendAlpha = source;
        bd.RenderTarget[i].DestBlendAlpha = destination;
        bd.RenderTarget[i].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[i].RenderTargetWriteMask = mask;
    }
    ID3D11BlendState *state = NULL;
    return d->lpVtbl->CreateBlendState(d, &bd, &state) == S_OK ? state : NULL;
}

/* Clears `count` targets to `clear`, then draws with `ps`, `colour` and `bits`, blending by `state` and `factor`. */
static void draw(ID3D11RenderTargetView **rtvs, UINT count, ID3D11PixelShader *ps, const float colour[4], const unsigned bits[4],
                 const float clear[4], ID3D11BlendState *state, const float factor[4]) {
    struct { float colour[4]; unsigned bits[4]; } constants;
    memcpy(constants.colour, colour, sizeof(constants.colour));
    memcpy(constants.bits, bits, sizeof(constants.bits));
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)cb, 0, NULL, &constants, 0, 0);
    for (UINT i = 0; i < count; ++i) ctx->lpVtbl->ClearRenderTargetView(ctx, rtvs[i], clear);
    ctx->lpVtbl->OMSetRenderTargets(ctx, count, rtvs, NULL);
    ctx->lpVtbl->OMSetBlendState(ctx, state, factor, 0xffffffffu);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 0, NULL, NULL);
}

static int near(unsigned got, unsigned expected) { return got + 1 >= expected && got <= expected + 1; }

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t n = 0;
    void *code = load("vs_main", &n);
    ID3D11VertexShader *vs = NULL;
    EXPECT(code && d->lpVtbl->CreateVertexShader(d, code, n, NULL, &vs) == S_OK);
    free(code);
    ID3D11PixelShader *ps_float = pixel("ps_float"), *ps_uint = pixel("ps_uint"), *ps_int = pixel("ps_int"), *ps_two = pixel("ps_two");
    EXPECT(ps_float && ps_uint && ps_int && ps_two);
    D3D11_BUFFER_DESC bd = {32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &cb) == S_OK);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &cb);
    const unsigned no_bits[4] = {0, 0, 0, 0};
    const float zero[4] = {0, 0, 0, 0}, half[4] = {0, 0, 0, 0.5f}, ones[4] = {1, 1, 1, 1};

    /* A8: alpha stored, blended by the alpha equation, masked by alpha's write bit. */
    struct target a8;
    if (make_target(&a8, DXGI_FORMAT_A8_UNORM, 0, DXGI_FORMAT_A8_UNORM)) return 1;
    const float opaque[4] = {0.0f, 0.25f, 0.5f, 1.0f}, translucent[4] = {0.0f, 0.25f, 0.5f, 0.5f}, quarter[4] = {1.0f, 1.0f, 1.0f, 0.25f};
    draw(&a8.rtv, 1, ps_float, opaque, no_bits, zero, NULL, NULL);
    EXPECT(alpha_of(&a8) == 0xff);
    draw(&a8.rtv, 1, ps_float, translucent, no_bits, zero, NULL, NULL);
    EXPECT(near(alpha_of(&a8), 128));
    ID3D11BlendState *over = blend(1, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_COLOR_WRITE_ENABLE_ALL);
    ID3D11BlendState *dest = blend(1, D3D11_BLEND_DEST_ALPHA, D3D11_BLEND_ZERO, D3D11_COLOR_WRITE_ENABLE_ALL);
    ID3D11BlendState *factor = blend(1, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ZERO, D3D11_COLOR_WRITE_ENABLE_ALL);
    ID3D11BlendState *saturate = blend(1, D3D11_BLEND_SRC_ALPHA_SAT, D3D11_BLEND_ZERO, D3D11_COLOR_WRITE_ENABLE_ALL);
    ID3D11BlendState *rgb = blend(0, D3D11_BLEND_ONE, D3D11_BLEND_ZERO,
        D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE);
    ID3D11BlendState *alpha = blend(0, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_COLOR_WRITE_ENABLE_ALPHA);
    EXPECT(over && dest && factor && saturate && rgb && alpha);
    draw(&a8.rtv, 1, ps_float, quarter, no_bits, half, over, NULL);            /* 0.25 + 0.5 * 0.75 */
    EXPECT(near(alpha_of(&a8), 159));
    draw(&a8.rtv, 1, ps_float, quarter, no_bits, half, dest, NULL);            /* 0.25 * 0.5 */
    EXPECT(near(alpha_of(&a8), 32));
    draw(&a8.rtv, 1, ps_float, ones, no_bits, zero, factor, half);             /* 1 * 0.5 */
    EXPECT(near(alpha_of(&a8), 128));
    draw(&a8.rtv, 1, ps_float, quarter, no_bits, half, saturate, NULL);        /* 0.25 * 1 */
    EXPECT(near(alpha_of(&a8), 64));
    draw(&a8.rtv, 1, ps_float, ones, no_bits, half, rgb, NULL);
    EXPECT(near(alpha_of(&a8), 128));
    draw(&a8.rtv, 1, ps_float, ones, no_bits, half, alpha, NULL);
    EXPECT(alpha_of(&a8) == 0xff);

    /* Two targets in one draw: RGBA8 takes the colour, A8 the second output's alpha. */
    struct target rgba;
    if (make_target(&rgba, DXGI_FORMAT_R8G8B8A8_UNORM, 0, DXGI_FORMAT_R8G8B8A8_UNORM)) return 1;
    ID3D11RenderTargetView *both[2] = {rgba.rtv, a8.rtv};
    const float mixed[4] = {0.2f, 0.4f, 0.6f, 0.8f};
    draw(both, 2, ps_two, mixed, no_bits, zero, NULL, NULL);
    unsigned texel = 0;
    if (read_texel(&rgba, &texel, 4)) return 1;
    EXPECT(near(texel & 0xff, 51) && near((texel >> 8) & 0xff, 102) && near((texel >> 16) & 0xff, 153) && near(texel >> 24, 204));
    EXPECT(near(alpha_of(&a8), 51));

    /* Outputs of another kind than their target's: their bits. */
    struct target uints, floats;
    if (make_target(&uints, DXGI_FORMAT_R32G32B32A32_UINT, DXGI_FORMAT_R32G32B32A32_TYPELESS, DXGI_FORMAT_R32G32B32A32_UINT)) return 1;
    if (make_target(&floats, DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32G32B32A32_TYPELESS, DXGI_FORMAT_R32G32B32A32_UINT)) return 1;
    const float green[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    unsigned got[4];
    draw(&uints.rtv, 1, ps_float, green, no_bits, zero, NULL, NULL);
    if (read_texel(&uints, got, 16)) return 1;
    EXPECT(got[0] == 0 && got[1] == 0x3f800000u && got[2] == 0 && got[3] == 0x3f800000u);
    const unsigned pattern[4] = {0x3f800000u, 0x40000000u, 0x12345678u, 0xbf800000u};
    draw(&floats.rtv, 1, ps_uint, zero, pattern, zero, NULL, NULL);
    if (read_texel(&floats, got, 16)) return 1;
    EXPECT(!memcmp(got, pattern, sizeof(got)));
    const unsigned negative[4] = {0xffffffffu, 5, 0x80000000u, 7};
    draw(&uints.rtv, 1, ps_int, zero, negative, zero, NULL, NULL);
    if (read_texel(&uints, got, 16)) return 1;
    EXPECT(!memcmp(got, negative, sizeof(got)));
    /* The same targets with their own kinds, as before. */
    draw(&uints.rtv, 1, ps_uint, zero, pattern, zero, NULL, NULL);
    if (read_texel(&uints, got, 16)) return 1;
    EXPECT(!memcmp(got, pattern, sizeof(got)));

    drop_target(&uints);
    drop_target(&floats);
    drop_target(&rgba);
    drop_target(&a8);
    over->lpVtbl->Release(over);
    dest->lpVtbl->Release(dest);
    factor->lpVtbl->Release(factor);
    saturate->lpVtbl->Release(saturate);
    rgb->lpVtbl->Release(rgb);
    alpha->lpVtbl->Release(alpha);
    ctx->lpVtbl->ClearState(ctx);
    cb->lpVtbl->Release(cb);
    ps_float->lpVtbl->Release(ps_float);
    ps_uint->lpVtbl->Release(ps_uint);
    ps_int->lpVtbl->Release(ps_int);
    ps_two->lpVtbl->Release(ps_two);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("kinds: ok\n");
    return 0;
}
