/* 8x MSAA: textures of eight samples, emulated on Metal as 4x images of twice the layers, and
 * the driver's own on Linux.
 * - CheckMultisampleQualityLevels: eight samples for RGBA8 and D32_FLOAT on Metal, not for the 128-bit R32G32B32A32 family; none
 *   on MoltenVK, where Tezhip refuses 8x textures.
 * - An 8x RGBA8 render target cleared, resolved: the clear colour (both halves cleared; one half would resolve to half of it).
 * - CopyResource into a second 8x texture, resolved: the same (both halves copied).
 * - A shader resource view and a depth-stencil view of 8x textures, and a depth clear.
 * - A draw: a quad whose right edge lies 2/16 pixel right of column 31's centre, white over black, resolved: columns
 *   left of it white, right of it black, column 31 five eighths white (D3D's 8x pattern has five samples left of the edge;
 *   Metal's 4x positions taken twice would give four, the first half alone two or three).
 * - Full-target draws, resolved, each half's samples numbered as D3D numbers them:
 *   - SV_SampleIndex over 8 in red: the eight indices' mean, 3.5/8 (each half seeing 0-3 would give 1.5/8);
 *   - SV_Coverage's bit 4 in red: half (the second half's coverage shifted to samples 4-7; unshifted, none), and all of it
 *     where the driver's own eight samples run the stage once a pixel;
 *   - white through an output SV_Coverage of 0xf0: half (samples 4-7; unsplit, none);
 *   - white through the blend state's sample mask 0x31 (samples 0, 4 and 5): three eighths (the first half's bits for
 *     both halves would give two, the second's four), and 0xff after it: all white;
 *   - the rasterizer's sample count over 8 in red and sample 5's x + 0.5 in green: 255 and 16 (D3D's 8x sample 5 lies
 *     at x -7/16; a count of 4 would give 128 and, sample 5 past it, 128).
 * - Shader reads of 8x views, after the index draw above into the texture and into layer 1 of a 2-layer 8x array
 *   (its layer 0 blue): each of the eight samples (s/8 in red; samples 4-7 in the second half), the sample count 8 and
 *   width 64; layer 1's eight samples through a Texture2DMSArray view, its 2 layers and 8 samples; and the texture's
 *   sample 5's position, -7/16.
 * Argument: the directory holding the msaa8.*.dxbc shaders (tests/d3d11/msaa8.sh). */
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

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static void *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/msaa8.%s.dxbc", directory, name);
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

static ID3D11Texture2D *texture(DXGI_FORMAT format, UINT samples, UINT bind) {
    D3D11_TEXTURE2D_DESC desc = {.Width = 64, .Height = 64, .MipLevels = 1, .ArraySize = 1, .Format = format, .SampleDesc = {samples, 0},
                                 .Usage = D3D11_USAGE_DEFAULT, .BindFlags = bind};
    ID3D11Texture2D *t = NULL;
    return d->lpVtbl->CreateTexture2D(d, &desc, NULL, &t) == S_OK ? t : NULL;
}

static unsigned texels[64 * 64];

/* A single-sampled 64x64 RGBA8 texture, read back into `texels`. */
static int plain_read(ID3D11Texture2D *source) {
    D3D11_TEXTURE2D_DESC sd = {.Width = 64, .Height = 64, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                               .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Texture2D *staging = NULL;
    if (d->lpVtbl->CreateTexture2D(d, &sd, NULL, &staging) != S_OK) return 0;
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)source);
    D3D11_MAPPED_SUBRESOURCE m;
    int mapped = ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m) == S_OK;
    if (mapped) {
        for (unsigned y = 0; y < 64; ++y) memcpy(texels + 64 * y, (char *)m.pData + y * m.RowPitch, 256);
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    }
    staging->lpVtbl->Release(staging);
    return mapped;
}

/* The resolve of an 8x RGBA8 texture, read back into `texels`. */
static int resolve_read(ID3D11Texture2D *source) {
    ID3D11Texture2D *single = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, D3D11_BIND_SHADER_RESOURCE);
    if (!single) return 0;
    ctx->lpVtbl->ResolveSubresource(ctx, (ID3D11Resource *)single, 0, (ID3D11Resource *)source, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    int read = plain_read(single);
    single->lpVtbl->Release(single);
    return read;
}

/* A full-target triangle over black through `ps` and the blend state's `mask`, resolved: texel (20, 20), with bit 32 set
 * when the resolve failed. */
static ID3D11VertexShader *full_vs;
static unsigned long long full_draw(ID3D11Texture2D *t, ID3D11RenderTargetView *rtv, ID3D11PixelShader *ps, UINT mask) {
    static const float black[4] = {0, 0, 0, 1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->OMSetBlendState(ctx, NULL, NULL, mask);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, full_vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 0, NULL, NULL);
    ctx->lpVtbl->OMSetBlendState(ctx, NULL, NULL, 0xffffffff);
    if (!resolve_read(t)) return 1ull << 32;
    return texels[64 * 20 + 20];
}

/* Whether texel channel `got` is within one of `expected` (a float's conversion rounded either way). */
static int channel_near(const char *what, unsigned x, unsigned got, unsigned expected) {
    if (got + 1 >= expected && got <= expected + 1) return 1;
    fprintf(stderr, "%s at x %u: %u, expected %u\n", what, x, got, expected);
    return 0;
}

/* Whether `got`'s red is within one of `low` or `high` (an average rounded either way). */
static int red_near(const char *what, unsigned long long got, unsigned low, unsigned high) {
    unsigned red = got & 0xff;
    if (!(got >> 32) && red + 1 >= low && red <= high + 1) return 1;
    fprintf(stderr, "%s: %09llx, expected red %u-%u\n", what, got, low, high);
    return 0;
}

/* The resolve of an 8x RGBA8 texture, read back: whether every texel is `expected`. */
static int resolves_to(ID3D11Texture2D *source, unsigned expected) {
    ID3D11Texture2D *single = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, D3D11_BIND_SHADER_RESOURCE);
    D3D11_TEXTURE2D_DESC sd = {.Width = 64, .Height = 64, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                               .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Texture2D *staging = NULL;
    if (!single || d->lpVtbl->CreateTexture2D(d, &sd, NULL, &staging) != S_OK) return 0;
    ctx->lpVtbl->ResolveSubresource(ctx, (ID3D11Resource *)single, 0, (ID3D11Resource *)source, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)single);
    D3D11_MAPPED_SUBRESOURCE m;
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m) != S_OK) return 0;
    int ok = 1;
    for (unsigned y = 0; y < 64 && ok; ++y)
        for (unsigned x = 0; x < 64 && ok; ++x) {
            unsigned got = ((unsigned *)((char *)m.pData + y * m.RowPitch))[x];
            /* Green, 127.5, rounds either way. */
            if (got != expected && got + 0x100 != expected) {
                fprintf(stderr, "texel (%u, %u): %08x, expected %08x\n", x, y, got, expected);
                ok = 0;
            }
        }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    staging->lpVtbl->Release(staging);
    single->lpVtbl->Release(single);
    return ok;
}

int main(int argc, char **argv) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    const char *target = getenv("TEZHIP_D3D11_TARGET");
    int metal = !target || !strcmp(target, "metal");
#if defined(__linux__) || defined(HOST_LINUX)
    const int eight = 1;    /* the hosts' own eight samples */
#else
    const int eight = metal;
#endif
    UINT levels = 9;
    EXPECT(d->lpVtbl->CheckMultisampleQualityLevels(d, DXGI_FORMAT_R8G8B8A8_UNORM, 8, &levels) == S_OK && levels == (eight ? 1u : 0u));
    EXPECT(d->lpVtbl->CheckMultisampleQualityLevels(d, DXGI_FORMAT_D32_FLOAT, 8, &levels) == S_OK && levels == (eight ? 1u : 0u));
    EXPECT(d->lpVtbl->CheckMultisampleQualityLevels(d, DXGI_FORMAT_R32G32B32A32_FLOAT, 8, &levels) == S_OK && levels == 0);
    EXPECT(d->lpVtbl->CheckMultisampleQualityLevels(d, DXGI_FORMAT_R8G8B8A8_UNORM, 4, &levels) == S_OK && levels == 1);
    /* Typeless formats have their typed members' counts (Unity asks for its render textures' so). */
    static const DXGI_FORMAT typeless[] = {DXGI_FORMAT_R16G16B16A16_TYPELESS, DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R32G8X24_TYPELESS,
                                           DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_B8G8R8A8_TYPELESS};
    for (unsigned k = 0; k < sizeof typeless / sizeof *typeless; ++k) {
        EXPECT(d->lpVtbl->CheckMultisampleQualityLevels(d, typeless[k], 4, &levels) == S_OK && levels == 1);
        EXPECT(d->lpVtbl->CheckMultisampleQualityLevels(d, typeless[k], 8, &levels) == S_OK && levels == (eight ? 1u : 0u));
    }
    EXPECT(d->lpVtbl->CheckMultisampleQualityLevels(d, DXGI_FORMAT_BC1_TYPELESS, 4, &levels) == S_OK && levels == 0);
    ID3D11Texture2D *t8 = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 8, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    if (!eight) {
        EXPECT(!t8);
        printf("msaa8: none on MoltenVK\n");
        return 0;
    }
    EXPECT(t8);
    D3D11_TEXTURE2D_DESC desc;
    t8->lpVtbl->GetDesc(t8, &desc);
    EXPECT(desc.SampleDesc.Count == 8 && desc.ArraySize == 1);

    /* A clear, resolved. */
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)t8, NULL, &rtv) == S_OK);
    static const float colour[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, colour);
    const unsigned expected = 0xffbf8040; /* (64, 128, 191, 255) */
    EXPECT(resolves_to(t8, expected));

    /* A copy into a second 8x texture, resolved. */
    ID3D11Texture2D *copy = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 8, D3D11_BIND_RENDER_TARGET);
    EXPECT(copy);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)copy, (ID3D11Resource *)t8);
    EXPECT(resolves_to(copy, expected));

    /* Views of 8x textures, and a depth clear. */
    ID3D11ShaderResourceView *srv = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)t8, NULL, &srv) == S_OK);
    D3D11_SHADER_RESOURCE_VIEW_DESC vd;
    srv->lpVtbl->GetDesc(srv, &vd);
    EXPECT(vd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DMS);
    ID3D11Texture2D *depth = texture(DXGI_FORMAT_D32_FLOAT, 8, D3D11_BIND_DEPTH_STENCIL);
    ID3D11DepthStencilView *dsv = NULL;
    EXPECT(depth && d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)depth, NULL, &dsv) == S_OK);
    ctx->lpVtbl->ClearDepthStencilView(ctx, dsv, D3D11_CLEAR_DEPTH, 0.5f, 0);
    ctx->lpVtbl->Flush(ctx);

    /* Typeless 8x textures through typed views: a clear resolved, and depth both bound and read. */
    ID3D11Texture2D *loose = texture(DXGI_FORMAT_R8G8B8A8_TYPELESS, 8, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    D3D11_RENDER_TARGET_VIEW_DESC loose_rd = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS};
    ID3D11RenderTargetView *loose_rtv = NULL;
    EXPECT(loose && d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)loose, &loose_rd, &loose_rtv) == S_OK);
    ctx->lpVtbl->ClearRenderTargetView(ctx, loose_rtv, colour);
    EXPECT(resolves_to(loose, expected));
    ID3D11Texture2D *loose_depth = texture(DXGI_FORMAT_R32G8X24_TYPELESS, 8, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
    D3D11_DEPTH_STENCIL_VIEW_DESC loose_dd = {.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, .ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS};
    D3D11_SHADER_RESOURCE_VIEW_DESC loose_sd = {.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS};
    ID3D11DepthStencilView *loose_dsv = NULL;
    ID3D11ShaderResourceView *loose_srv = NULL;
    EXPECT(loose_depth && d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)loose_depth, &loose_dd, &loose_dsv) == S_OK);
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)loose_depth, &loose_sd, &loose_srv) == S_OK);
    ctx->lpVtbl->ClearDepthStencilView(ctx, loose_dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.5f, 3);
    ctx->lpVtbl->Flush(ctx);
    loose_srv->lpVtbl->Release(loose_srv);
    loose_dsv->lpVtbl->Release(loose_dsv);
    loose_depth->lpVtbl->Release(loose_depth);
    loose_rtv->lpVtbl->Release(loose_rtv);
    loose->lpVtbl->Release(loose);

    /* A draw over both halves. */
    size_t vs_size = 0, ps_size = 0;
    void *vs_code = argc > 1 ? load(argv[1], "vs_edge", &vs_size) : NULL;
    void *ps_code = argc > 1 ? load(argv[1], "ps_white", &ps_size) : NULL;
    EXPECT(vs_code && ps_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);
    D3D11_RASTERIZER_DESC rd = {.FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_NONE, .DepthClipEnable = 1, .MultisampleEnable = 1};
    ID3D11RasterizerState *rs = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rd, &rs) == S_OK);
    static const float black[4] = {0, 0, 0, 1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    D3D11_VIEWPORT vp = {0, 0, 64, 64, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &vp);
    ctx->lpVtbl->RSSetState(ctx, rs);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 4, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 0, NULL, NULL);
    EXPECT(resolve_read(t8));
    /* Five eighths of 255, rounded either way. */
    unsigned edge = texels[64 * 20 + 31] & 0xff;
    if (edge != 159 && edge != 160) fprintf(stderr, "column 31: %08x\n", texels[64 * 20 + 31]);
    EXPECT(edge == 159 || edge == 160);
    EXPECT(texels[64 * 20 + 30] == 0xffffffff && texels[64 * 20 + 32] == 0xff000000);

    /* Each half's samples as D3D numbers them. */
    static const char *const names[] = {"vs_full", "ps_sample", "ps_coverage", "ps_omask", "ps_raster", "ps_read", "ps_texpos"};
    void *codes[7];
    size_t sizes[7];
    for (int k = 0; k < 7; k++) {
        codes[k] = load(argv[1], names[k], &sizes[k]);
        EXPECT(codes[k]);
    }
    ID3D11PixelShader *sampled = NULL, *covered = NULL, *omask = NULL, *raster = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, codes[0], sizes[0], NULL, &full_vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[1], sizes[1], NULL, &sampled) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[2], sizes[2], NULL, &covered) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[3], sizes[3], NULL, &omask) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[4], sizes[4], NULL, &raster) == S_OK);
    /* Red per sample: round(255 s / 8), halves 48 and 175.25, their mean 111.6. */
    /* Each reported, then all expected. */
    int split = red_near("SV_SampleIndex", full_draw(t8, rtv, sampled, 0xffffffff), 111, 112);
    /* The driver's own eight samples run the stage once a pixel, all eight bits set. */
    split &= red_near("SV_Coverage in", full_draw(t8, rtv, covered, 0xffffffff), metal ? 127 : 255, metal ? 128 : 255);
    split &= red_near("SV_Coverage out", full_draw(t8, rtv, omask, 0xffffffff), 127, 128);
    split &= red_near("sample mask 0x31", full_draw(t8, rtv, ps, 0x31), 95, 96);
    split &= red_near("sample mask 0xff", full_draw(t8, rtv, ps, 0xff), 255, 255);
    unsigned long long rasterizer = full_draw(t8, rtv, raster, 0xffffffff);
    split &= red_near("rasterizer count", rasterizer, 255, 255) && red_near("rasterizer position", rasterizer >> 8, 16, 16);
    EXPECT(split);

    /* Typeless textures resolved as sRGB average linear values: half of white is 188, where their UNORM is 127.5. Mask 3 of four
     * samples, 15 of eight. An sRGB source resolves into a typeless texture too. */
    for (unsigned k = 0; k < 4; ++k) {
        const UINT samples = k & 1 ? 8 : 4;
        ID3D11Texture2D *many = texture(k & 2 ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_TYPELESS, samples, D3D11_BIND_RENDER_TARGET);
        ID3D11Texture2D *one = texture(DXGI_FORMAT_R8G8B8A8_TYPELESS, 1, D3D11_BIND_SHADER_RESOURCE);
        D3D11_RENDER_TARGET_VIEW_DESC md = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS};
        ID3D11RenderTargetView *many_rtv = NULL;
        EXPECT(many && one && d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)many, &md, &many_rtv) == S_OK);
        unsigned long long unorm = full_draw(many, many_rtv, ps, samples == 8 ? 15 : 3);
        if (!(k & 2)) EXPECT(red_near("typeless resolved as UNORM", unorm, 127, 128));
        ctx->lpVtbl->ResolveSubresource(ctx, (ID3D11Resource *)one, 0, (ID3D11Resource *)many, 0, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
        EXPECT(plain_read(one) && red_near(k & 2 ? "sRGB resolved into typeless" : "typeless resolved as sRGB", texels[64 * 20 + 20], 188, 188));
        many_rtv->lpVtbl->Release(many_rtv);
        one->lpVtbl->Release(one);
        many->lpVtbl->Release(many);
    }
    raster->lpVtbl->Release(raster);

    /* Shader reads of 8x views. */
    ID3D11PixelShader *reader = NULL, *texpos = NULL;
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[5], sizes[5], NULL, &reader) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[6], sizes[6], NULL, &texpos) == S_OK);
    D3D11_TEXTURE2D_DESC ad = {.Width = 64, .Height = 64, .MipLevels = 1, .ArraySize = 2, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                               .SampleDesc = {8, 0}, .Usage = D3D11_USAGE_DEFAULT,
                               .BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
    ID3D11Texture2D *pair = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &ad, NULL, &pair) == S_OK);
    ID3D11RenderTargetView *both = NULL, *second = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)pair, NULL, &both) == S_OK);
    D3D11_RENDER_TARGET_VIEW_DESC rvd = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY};
    rvd.Texture2DMSArray.FirstArraySlice = 1;
    rvd.Texture2DMSArray.ArraySize = 1;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)pair, &rvd, &second) == S_OK);
    static const float blue[4] = {0, 0, 1, 1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, both, blue);
    full_draw(t8, rtv, sampled, 0xffffffff);
    full_draw(pair, second, sampled, 0xffffffff);
    ID3D11ShaderResourceView *pair_srv = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)pair, NULL, &pair_srv) == S_OK);
    ID3D11Texture2D *plain = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, D3D11_BIND_RENDER_TARGET);
    ID3D11RenderTargetView *plain_rtv = NULL;
    EXPECT(plain && d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)plain, NULL, &plain_rtv) == S_OK);
    ID3D11ShaderResourceView *views[2] = {srv, pair_srv};
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 2, views);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &plain_rtv, NULL);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, full_vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, reader, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 0, NULL, NULL);
    EXPECT(plain_read(plain));
    /* round(255 s / 8) for each sample. */
    static const unsigned stored[8] = {0, 32, 64, 96, 128, 159, 191, 223};
    int reads = 1;
    for (unsigned x = 0; x < 8; x++) {
        reads &= channel_near("Texture2DMS sample", x, texels[64 * 20 + x] & 0xff, stored[x]);
        reads &= channel_near("Texture2DMSArray sample", x, texels[64 * 20 + 10 + x] & 0xff, stored[x]);
    }
    reads &= channel_near("Texture2DMS samples", 8, texels[64 * 20 + 8] & 0xff, 255);
    reads &= channel_near("Texture2DMS width", 8, (texels[64 * 20 + 8] >> 8) & 0xff, 64);
    reads &= channel_near("Texture2DMSArray layers", 18, texels[64 * 20 + 18] & 0xff, 64);
    reads &= channel_near("Texture2DMSArray samples", 18, (texels[64 * 20 + 18] >> 8) & 0xff, 255);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &plain_rtv, NULL);
    ctx->lpVtbl->PSSetShader(ctx, texpos, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 0, NULL, NULL);
    EXPECT(plain_read(plain));
    reads &= channel_near("sample_pos", 0, texels[64 * 20] & 0xff, 16);
    EXPECT(reads);
    ID3D11ShaderResourceView *none[2] = {NULL, NULL};
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 2, none);
    plain_rtv->lpVtbl->Release(plain_rtv);
    plain->lpVtbl->Release(plain);
    pair_srv->lpVtbl->Release(pair_srv);
    second->lpVtbl->Release(second);
    both->lpVtbl->Release(both);
    pair->lpVtbl->Release(pair);
    texpos->lpVtbl->Release(texpos);
    reader->lpVtbl->Release(reader);
    omask->lpVtbl->Release(omask);
    covered->lpVtbl->Release(covered);
    sampled->lpVtbl->Release(sampled);
    full_vs->lpVtbl->Release(full_vs);
    for (int k = 0; k < 7; k++) free(codes[k]);

    rs->lpVtbl->Release(rs);
    ps->lpVtbl->Release(ps);
    vs->lpVtbl->Release(vs);
    free(vs_code);
    free(ps_code);

    dsv->lpVtbl->Release(dsv);
    depth->lpVtbl->Release(depth);
    srv->lpVtbl->Release(srv);
    copy->lpVtbl->Release(copy);
    rtv->lpVtbl->Release(rtv);
    t8->lpVtbl->Release(t8);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("msaa8: ok\n");
    return 0;
}
