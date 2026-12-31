/* D3D11 2D textures of many formats: initial data for every level and layer, copies of whole
 * resources and of regions between subresources, UpdateSubresource, staging maps, render target
 * clears through typeless casts at a level and layer, integer clears, and dynamic textures. Every
 * byte read back is checked. */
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

enum { SIDE = 12, MIPS = 3, LAYERS = 2 };

typedef struct { DXGI_FORMAT format; unsigned bytes; unsigned block; } Format;
static const Format formats[] = {
    {DXGI_FORMAT_R8G8B8A8_UNORM, 4, 1},       {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 4, 1}, {DXGI_FORMAT_B8G8R8A8_UNORM, 4, 1},
    {DXGI_FORMAT_R16G16B16A16_FLOAT, 8, 1},   {DXGI_FORMAT_R32G32_FLOAT, 8, 1},        {DXGI_FORMAT_R32G32B32A32_UINT, 16, 1},
    {DXGI_FORMAT_R32_UINT, 4, 1},             {DXGI_FORMAT_R8_UNORM, 1, 1},            {DXGI_FORMAT_R16G16_SNORM, 4, 1},
    {DXGI_FORMAT_R10G10B10A2_UNORM, 4, 1},    {DXGI_FORMAT_R11G11B10_FLOAT, 4, 1},     {DXGI_FORMAT_R9G9B9E5_SHAREDEXP, 4, 1},
    {DXGI_FORMAT_B5G6R5_UNORM, 2, 1},         {DXGI_FORMAT_B5G5R5A1_UNORM, 2, 1},      {DXGI_FORMAT_BC1_UNORM, 8, 4},
    {DXGI_FORMAT_BC3_UNORM_SRGB, 16, 4},      {DXGI_FORMAT_BC5_SNORM, 16, 4},          {DXGI_FORMAT_BC7_UNORM, 16, 4},
};

static unsigned extent(unsigned level) { return SIDE >> level ? SIDE >> level : 1; }
static unsigned units(unsigned texels, unsigned block) { return (texels + block - 1) / block; }
/* The byte of a subresource's row and column (in texels or blocks) a test writes there. */
static unsigned char pattern(unsigned sub, unsigned row, unsigned column, unsigned k) {
    return (unsigned char)(sub * 53 + row * 17 + column * 7 + k * 3 + 1);
}

static ID3D11Texture2D *texture(ID3D11Device *d, DXGI_FORMAT format, D3D11_USAGE usage, UINT bind, UINT cpu, UINT mips, UINT layers,
                                const D3D11_SUBRESOURCE_DATA *data) {
    D3D11_TEXTURE2D_DESC desc = {.Width = SIDE, .Height = SIDE, .MipLevels = mips, .ArraySize = layers, .Format = format,
                                 .SampleDesc = {1, 0}, .Usage = usage, .BindFlags = bind, .CPUAccessFlags = cpu};
    ID3D11Texture2D *t = NULL;
    return d->lpVtbl->CreateTexture2D(d, &desc, data, &t) == S_OK ? t : NULL;
}

/* Copies `t` whole into a staging texture and compares each subresource with `expected(sub, row,
 * column, k)`, or with what `check` names. */
static int read_back(ID3D11Device *d, ID3D11DeviceContext *ctx, ID3D11Texture2D *t, Format f, UINT mips, UINT layers,
                     unsigned char (*expected)(unsigned, unsigned, unsigned, unsigned)) {
    ID3D11Texture2D *staging = texture(d, f.format, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, mips, layers, NULL);
    EXPECT(staging);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)t);
    for (unsigned layer = 0; layer < layers; layer++) {
        for (unsigned level = 0; level < mips; level++) {
            unsigned sub = level + layer * mips;
            D3D11_MAPPED_SUBRESOURCE mapped;
            EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, sub, D3D11_MAP_READ, 0, &mapped) == S_OK);
            unsigned width = units(extent(level), f.block), height = units(extent(level), f.block);
            EXPECT(mapped.RowPitch >= width * f.bytes);
            for (unsigned row = 0; row < height; row++)
                for (unsigned column = 0; column < width; column++)
                    for (unsigned k = 0; k < f.bytes; k++) {
                        unsigned char got = ((unsigned char *)mapped.pData)[row * mapped.RowPitch + column * f.bytes + k];
                        if (got != expected(sub, row, column, k)) {
                            fprintf(stderr, "format %u sub %u row %u column %u byte %u: %u, expected %u\n", f.format, sub, row, column,
                                    k, got, expected(sub, row, column, k));
                            return 1;
                        }
                    }
            ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, sub);
        }
    }
    staging->lpVtbl->Release(staging);
    return 0;
}

/* After the region tests: subresource 4 (level 1, layer 1) took the update box, subresource 1
 * (level 1, layer 0) the copied region. */
static Format region_format;
static unsigned char after_regions(unsigned sub, unsigned row, unsigned column, unsigned k) {
    unsigned block = region_format.block;
    /* UpdateSubresource wrote rows 1-2, columns 2-3 (in units) of subresource 4 with pattern 99. */
    if (sub == 4 && row >= 1 && row < 3 && column >= 2 && column < 4) return pattern(99, row - 1, column - 2, k);
    /* CopySubresourceRegion moved units [0, n) x [0, n) of subresource 3 (level 0, layer 1) to (at, 0) of subresource 1:
     * 2 texels to column 1, or for block formats, whose level 1 is two blocks wide, 1 block to column 0. */
    unsigned n = block == 1 ? 2 : 1, at = block == 1 ? 1 : 0;
    if (sub == 1 && row < n && column >= at && column < at + n) return pattern(3, row, column - at, k);
    return pattern(sub, row, column, k);
}

static int formats_round_trip(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    static unsigned char storage[MIPS * LAYERS][SIDE * (SIDE * 16 + 4)];
    for (unsigned i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
        Format f = formats[i];
        D3D11_SUBRESOURCE_DATA data[MIPS * LAYERS];
        for (unsigned layer = 0; layer < LAYERS; layer++)
            for (unsigned level = 0; level < MIPS; level++) {
                unsigned sub = level + layer * MIPS;
                unsigned width = units(extent(level), f.block), height = units(extent(level), f.block);
                unsigned pitch = width * f.bytes + 4;   /* rows apart by more than they hold */
                for (unsigned row = 0; row < height; row++)
                    for (unsigned column = 0; column < width; column++)
                        for (unsigned k = 0; k < f.bytes; k++) storage[sub][row * pitch + column * f.bytes + k] = pattern(sub, row, column, k);
                data[sub] = (D3D11_SUBRESOURCE_DATA){.pSysMem = storage[sub], .SysMemPitch = pitch};
            }
        ID3D11Texture2D *t = texture(d, f.format, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, MIPS, LAYERS, data);
        if (!t) {
            fprintf(stderr, "format %u: texture refused\n", f.format);
            return 1;
        }
        if (read_back(d, ctx, t, f, MIPS, LAYERS, pattern)) return 1;
        /* A box of subresource 4 updated, and a region copied between subresources. */
        unsigned char update[2 * 2 * 16];
        unsigned update_pitch = 2 * f.bytes;
        for (unsigned row = 0; row < 2; row++)
            for (unsigned column = 0; column < 2; column++)
                for (unsigned k = 0; k < f.bytes; k++) update[row * update_pitch + column * f.bytes + k] = pattern(99, row, column, k);
        D3D11_BOX box = {2 * f.block, 1 * f.block, 0, 4 * f.block, 3 * f.block, 1};
        ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)t, 4, &box, update, update_pitch, 0);
        unsigned n = f.block == 1 ? 2 : 1, at = f.block == 1 ? 1 : 0;
        D3D11_BOX from = {0, 0, 0, n * f.block, n * f.block, 1};
        ctx->lpVtbl->CopySubresourceRegion(ctx, (ID3D11Resource *)t, 1, at * f.block, 0, 0, (ID3D11Resource *)t, 3, &from);
        region_format = f;
        if (read_back(d, ctx, t, f, MIPS, LAYERS, after_regions)) return 1;
        t->lpVtbl->Release(t);
    }
    return 0;
}

static unsigned char cleared_value;
static unsigned char cleared(unsigned sub, unsigned row, unsigned column, unsigned k) {
    (void)row; (void)column; (void)k;
    return sub == 4 ? cleared_value : 0;
}

/* Typeless RGBA8 rendered through UNORM and sRGB views of level 1, layer 1 alone. */
static int typeless_clears(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    static unsigned char zeros[SIDE * SIDE * 4];
    D3D11_SUBRESOURCE_DATA data[MIPS * LAYERS];
    for (unsigned s = 0; s < MIPS * LAYERS; s++) data[s] = (D3D11_SUBRESOURCE_DATA){.pSysMem = zeros, .SysMemPitch = SIDE * 4};
    ID3D11Texture2D *t = texture(d, DXGI_FORMAT_R8G8B8A8_TYPELESS, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                                 0, MIPS, LAYERS, data);
    EXPECT(t);
    D3D11_RENDER_TARGET_VIEW_DESC desc = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY};
    desc.Texture2DArray.MipSlice = 1;
    desc.Texture2DArray.FirstArraySlice = 1;
    desc.Texture2DArray.ArraySize = 1;
    ID3D11RenderTargetView *rtv = NULL;
    /* Typeless views and views of another family are refused. */
    desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)t, &desc, &rtv) == E_INVALIDARG && !rtv);
    desc.Format = DXGI_FORMAT_R16G16_FLOAT;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)t, &desc, &rtv) == E_INVALIDARG && !rtv);
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)t, &desc, &rtv) == S_OK);
    const float half[4] = {0.502f, 0.502f, 0.502f, 0.502f};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, half);
    rtv->lpVtbl->Release(rtv);
    cleared_value = 128;
    Format f = {DXGI_FORMAT_R8G8B8A8_UNORM, 4, 1};
    if (read_back(d, ctx, t, f, MIPS, LAYERS, cleared)) return 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)t, &desc, &rtv) == S_OK);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, half);
    rtv->lpVtbl->Release(rtv);
    /* 0.5 linear is 188 in sRGB (alpha stays linear: 128). */
    Format srgb = {DXGI_FORMAT_R8G8B8A8_UNORM, 4, 1};
    ID3D11Texture2D *staging = texture(d, DXGI_FORMAT_R8G8B8A8_TYPELESS, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, MIPS, LAYERS, NULL);
    EXPECT(staging);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)t);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 4, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const unsigned char *texel = mapped.pData;
    EXPECT(texel[0] == 188 && texel[1] == 188 && texel[2] == 188 && texel[3] == 128);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 4);
    (void)srgb;
    staging->lpVtbl->Release(staging);
    t->lpVtbl->Release(t);
    return 0;
}

/* An integer target clears to its colour truncated: 7.9 is 7, -3.5 as SINT is -3. */
static int integer_clears(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    ID3D11Texture2D *t = texture(d, DXGI_FORMAT_R32G32_SINT, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 1, 1, NULL);
    ID3D11Texture2D *staging = texture(d, DXGI_FORMAT_R32G32_SINT, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 1, 1, NULL);
    EXPECT(t && staging);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)t, NULL, &rtv) == S_OK);
    const float values[4] = {7.9f, -3.5f, 0, 0};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, values);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)t);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const int *words = mapped.pData;
    EXPECT(words[0] == 7 && words[1] == -3);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    t->lpVtbl->Release(t);
    return 0;
}

static unsigned char dynamic_value(unsigned sub, unsigned row, unsigned column, unsigned k) { return pattern(sub + 40, row, column, k); }

/* A dynamic texture written through WRITE_DISCARD maps, twice. */
static int dynamic_textures(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    ID3D11Texture2D *t = texture(d, DXGI_FORMAT_R16G16_FLOAT, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 1, 1,
                                 NULL);
    EXPECT(t);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)t, 0, D3D11_MAP_WRITE, 0, &mapped) == E_INVALIDARG);
    for (int round = 0; round < 2; round++) {
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)t, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
        EXPECT(mapped.RowPitch >= SIDE * 4);
        for (unsigned row = 0; row < SIDE; row++)
            for (unsigned column = 0; column < SIDE; column++)
                for (unsigned k = 0; k < 4; k++)
                    ((unsigned char *)mapped.pData)[row * mapped.RowPitch + column * 4 + k] =
                        round ? dynamic_value(0, row, column, k) : 0;
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)t, 0);
    }
    Format f = {DXGI_FORMAT_R16G16_FLOAT, 4, 1};
    if (read_back(d, ctx, t, f, 1, 1, dynamic_value)) return 1;
    t->lpVtbl->Release(t);
    return 0;
}

/* A 4-sample target cleared through its view, resolved into a single-sampled texture; that one resolved into another,
 * which copies it, as drivers do. */
static int resolves(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    D3D11_TEXTURE2D_DESC desc = {.Width = 8, .Height = 8, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {4, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *msaa = NULL, *single = NULL, *other = NULL, *staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &msaa) == S_OK);
    desc.SampleDesc.Count = 1;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &single) == S_OK && d->lpVtbl->CreateTexture2D(d, &desc, NULL, &other) == S_OK);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &staging) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)msaa, NULL, &rtv) == S_OK);
    const float colour[4] = {0.25f, 0.502f, 0.75f, 1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, colour);
    ctx->lpVtbl->ResolveSubresource(ctx, (ID3D11Resource *)single, 0, (ID3D11Resource *)msaa, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    ctx->lpVtbl->ResolveSubresource(ctx, (ID3D11Resource *)other, 0, (ID3D11Resource *)single, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    for (int k = 0; k < 2; k++) {
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)(k ? other : single));
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        const unsigned char *texel = (const unsigned char *)mapped.pData + 7 * mapped.RowPitch + 7 * 4;
        EXPECT(abs(texel[0] - 64) <= 1 && abs(texel[1] - 128) <= 1 && abs(texel[2] - 191) <= 1 && texel[3] == 255);
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    }
    other->lpVtbl->Release(other);
    rtv->lpVtbl->Release(rtv);
    msaa->lpVtbl->Release(msaa);
    single->lpVtbl->Release(single);
    staging->lpVtbl->Release(staging);
    return 0;
}

/* A checkerboard's levels generated: each texel of levels 1 and 2 averages black and white. */
static int generated_mips(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    unsigned char board[8][8][4];
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            unsigned char v = (x + y) % 2 ? 255 : 0;
            board[y][x][0] = board[y][x][1] = board[y][x][2] = v;
            board[y][x][3] = 255;
        }
    D3D11_TEXTURE2D_DESC desc = {.Width = 8, .Height = 8, .MipLevels = 3, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE,
                                 .MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS};
    ID3D11Texture2D *t = NULL, *staging = NULL;
    /* Generating levels needs a render target. */
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &t) == E_INVALIDARG);
    desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &t) == S_OK);
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)t, 0, NULL, board, sizeof(board[0]), 0);
    ID3D11ShaderResourceView *srv = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)t, NULL, &srv) == S_OK);
    ctx->lpVtbl->GenerateMips(ctx, srv);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &staging) == S_OK);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)t);
    for (unsigned level = 1; level < 3; level++) {
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, level, D3D11_MAP_READ, 0, &mapped) == S_OK);
        for (unsigned y = 0; y < (8u >> level); y++)
            for (unsigned x = 0; x < (8u >> level); x++) {
                const unsigned char *texel = (const unsigned char *)mapped.pData + y * mapped.RowPitch + x * 4;
                if (abs(texel[0] - 128) > 1 || texel[3] != 255) {
                    fprintf(stderr, "level %u (%u, %u): %u %u %u %u\n", level, x, y, texel[0], texel[1], texel[2], texel[3]);
                    return 1;
                }
            }
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, level);
    }
    srv->lpVtbl->Release(srv);
    t->lpVtbl->Release(t);
    staging->lpVtbl->Release(staging);
    return 0;
}

int main(void) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *ctx = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    /* A cube needs six square layers; a mip chain no longer than the texture's. */
    D3D11_TEXTURE2D_DESC cube = {.Width = 8, .Height = 8, .MipLevels = 1, .ArraySize = 5, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {1, 0}, .BindFlags = D3D11_BIND_SHADER_RESOURCE, .MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE};
    ID3D11Texture2D *refused = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &cube, NULL, &refused) == E_INVALIDARG && !refused);
    cube.ArraySize = 6;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &cube, NULL, &refused) == S_OK && refused);
    ID3D11ShaderResourceView *srv = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)refused, NULL, &srv) == S_OK);
    D3D11_SHADER_RESOURCE_VIEW_DESC view;
    srv->lpVtbl->GetDesc(srv, &view);
    EXPECT(view.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE && view.TextureCube.MipLevels == 1);
    srv->lpVtbl->Release(srv);
    refused->lpVtbl->Release(refused);
    cube.MiscFlags = 0;
    cube.MipLevels = 5;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &cube, NULL, &refused) == E_INVALIDARG);
    cube.MipLevels = 0;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &cube, NULL, &refused) == S_OK);
    D3D11_TEXTURE2D_DESC got;
    refused->lpVtbl->GetDesc(refused, &got);
    EXPECT(got.MipLevels == 4);
    refused->lpVtbl->Release(refused);

    if (formats_round_trip(d, ctx) || typeless_clears(d, ctx) || integer_clears(d, ctx) || dynamic_textures(d, ctx) || resolves(d, ctx) ||
        generated_mips(d, ctx))
        return 1;
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("textures: ok\n");
    return 0;
}
