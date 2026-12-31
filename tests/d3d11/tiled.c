/* Tiled resources (D3D11.2): both targets, and Metal with TEZHIP_D3D11_TILED=textures.
 * - OPTIONS1 and OPTIONS2 report one tier; MINIMUM_ filters are taken exactly where OPTIONS1.MinMaxFiltering says so.
 * - Without a tier (host Vulkan; Metal where the self-test fails): tiled resources and pools refused, no tiled quality
 *   levels.
 * - Refusals: a bound pool, a pool not of whole tiles, a tiled texture with samples, initial data or STAGING usage.
 * - GetResourceTiling of a 512x512 RGBA8 texture of 10 levels (16 + 4 + 1 standard tiles, 7 packed levels in one tile).
 * - A 256x256 RGBA8 texture of 2x2 tiles: (0,0) and (1,0) mapped to pool tile 0 (aliased), (1,1) to pool tile 1, (0,1)
 *   null. An update of a pattern into all of it, read back: (1,1) holds its part, (0,0) and (1,0) the same texels (one
 *   of their parts), (0,1) zeros. CopyTiles of tile (1,1) gives its texels row by row; UpdateTiles writes it;
 *   CopyTileMappings gives a second texture's tile (0,0) the first's (1,1), which mapping a tile of another pool unmaps.
 * - The 10-level texture's tail mapped: its level 5 (16x16) takes an update and gives it back, and CopyTiles of the tail
 *   holds it after levels 3 and 4.
 * - ResizeTilePool: grown, a tile past the old size maps and holds data; shrunk, tiles past it are refused; sizes not
 *   of whole tiles refused. A deferred context's UpdateTileMappings, UpdateTiles and CopyTiles take effect when its
 *   command list runs.
 * - Residency (argument: tests/d3d12/status.cs.dxbc): CheckAccessFullyMapped true but for the null tile (0,1), and the
 *   status 0xffffffff where resident, else 0.
 * - A 2-tile buffer with tile 0 mapped: an update of all of it keeps tile 0 and reads zeros from tile 1. Skipped with
 *   TEZHIP_D3D11_TILED=textures (macOS 26.3's sparse buffers ignore their mappings). */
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
static ID3D11DeviceContext2 *ctx2;

static void *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *data = malloc((size_t)n);
    if (fread(data, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(data);
        return NULL;
    }
    fclose(f);
    *size = (size_t)n;
    return data;
}

static ID3D11Texture2D *texture(UINT side, UINT levels, UINT misc, UINT bind) {
    D3D11_TEXTURE2D_DESC desc = {.Width = side, .Height = side, .MipLevels = levels, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = bind, .MiscFlags = misc};
    ID3D11Texture2D *t = NULL;
    return d->lpVtbl->CreateTexture2D(d, &desc, NULL, &t) == S_OK ? t : NULL;
}
static ID3D11Buffer *buffer(UINT bytes, D3D11_USAGE usage, UINT bind, UINT cpu, UINT misc) {
    D3D11_BUFFER_DESC desc = {.ByteWidth = bytes, .Usage = usage, .BindFlags = bind, .CPUAccessFlags = cpu, .MiscFlags = misc};
    ID3D11Buffer *b = NULL;
    return d->lpVtbl->CreateBuffer(d, &desc, NULL, &b) == S_OK ? b : NULL;
}

/* Level `level` of `t` (side `side` there) read back into `out`. */
static int read_texture(ID3D11Texture2D *t, UINT level, UINT side, UINT *out) {
    D3D11_TEXTURE2D_DESC desc = {.Width = side, .Height = side, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Texture2D *s = NULL;
    if (d->lpVtbl->CreateTexture2D(d, &desc, NULL, &s) != S_OK) return 0;
    ctx->lpVtbl->CopySubresourceRegion(ctx, (ID3D11Resource *)s, 0, 0, 0, 0, (ID3D11Resource *)t, level, NULL);
    D3D11_MAPPED_SUBRESOURCE m;
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)s, 0, D3D11_MAP_READ, 0, &m) != S_OK) return 0;
    for (UINT y = 0; y < side; ++y) memcpy(out + y * side, (char *)m.pData + y * m.RowPitch, side * 4);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)s, 0);
    s->lpVtbl->Release(s);
    return 1;
}
static int read_buffer(ID3D11Buffer *b, UINT bytes, void *out) {
    ID3D11Buffer *s = buffer(bytes, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0);
    if (!s) return 0;
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)s, (ID3D11Resource *)b);
    D3D11_MAPPED_SUBRESOURCE m;
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)s, 0, D3D11_MAP_READ, 0, &m) != S_OK) return 0;
    memcpy(out, m.pData, bytes);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)s, 0);
    s->lpVtbl->Release(s);
    return 1;
}
static UINT pattern(UINT x, UINT y) { return 0xff000000u | (y << 8) | x; }
/* Whether quadrant (qx, qy) of a 256x256 readback holds, at each texel, `expected(x, y)` of quadrant (ex, ey). */
static int quadrant_is(const UINT *texels, UINT qx, UINT qy, UINT ex, UINT ey) {
    for (UINT y = 0; y < 128; ++y)
        for (UINT x = 0; x < 128; ++x)
            if (texels[(qy * 128 + y) * 256 + qx * 128 + x] != pattern(ex * 128 + x, ey * 128 + y)) return 0;
    return 1;
}
static int quadrant_all(const UINT *texels, UINT qx, UINT qy, UINT value) {
    for (UINT y = 0; y < 128; ++y)
        for (UINT x = 0; x < 128; ++x)
            if (texels[(qy * 128 + y) * 256 + qx * 128 + x] != value) return 0;
    return 1;
}
static HRESULT map_tile(ID3D11Resource *r, UINT x, UINT y, UINT sub, ID3D11Buffer *pool, UINT flag, UINT tile) {
    D3D11_TILED_RESOURCE_COORDINATE c = {x, y, 0, sub};
    UINT count = 1;
    return ctx2->lpVtbl->UpdateTileMappings(ctx2, r, 1, &c, NULL, pool, 1, &flag, &tile, &count, 0);
}

int main(int argc, char **argv) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    ID3D11Device2 *d2 = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D11Device2, (void **)&d2) == S_OK);
    EXPECT(ctx->lpVtbl->QueryInterface(ctx, &IID_ID3D11DeviceContext2, (void **)&ctx2) == S_OK);
    D3D11_FEATURE_DATA_D3D11_OPTIONS1 o1;
    D3D11_FEATURE_DATA_D3D11_OPTIONS2 o2;
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS1, &o1, sizeof(o1)) == S_OK);
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS2, &o2, sizeof(o2)) == S_OK);
    EXPECT(o1.TiledResourcesTier == o2.TiledResourcesTier && o1.MapOnDefaultBuffers);
    D3D11_SAMPLER_DESC sd = {.Filter = (D3D11_FILTER)0x100, .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
                             .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP, .MaxLOD = 1000};
    ID3D11SamplerState *minimum = NULL;
    EXPECT((d->lpVtbl->CreateSamplerState(d, &sd, &minimum) == S_OK) == (o1.MinMaxFiltering != 0));
    if (minimum) minimum->lpVtbl->Release(minimum);
    UINT levels = 9;
    ID3D11Buffer *pool = NULL;
    if (o1.TiledResourcesTier == D3D11_TILED_RESOURCES_NOT_SUPPORTED) {
        EXPECT(!buffer(4 << 16, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_TILE_POOL));
        EXPECT(!texture(256, 1, D3D11_RESOURCE_MISC_TILED, D3D11_BIND_SHADER_RESOURCE));
        EXPECT(d2->lpVtbl->CheckMultisampleQualityLevels1(d2, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &levels) == S_OK && levels == 0);
        printf("tiled: no tier\n");
        return 0;
    }
    const char *mode = getenv("TEZHIP_D3D11_TILED");
    int textures_only = mode && !strcmp(mode, "textures");
    EXPECT(o1.TiledResourcesTier == D3D11_TILED_RESOURCES_TIER_2);

    /* Refusals and quality levels. */
    EXPECT(!buffer(4 << 16, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_TILE_POOL));
    EXPECT(!buffer((4 << 16) + 4, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_TILE_POOL));
    D3D11_TEXTURE2D_DESC bad = {.Width = 256, .Height = 256, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                .SampleDesc = {4, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET,
                                .MiscFlags = D3D11_RESOURCE_MISC_TILED};
    ID3D11Texture2D *refused = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &bad, NULL, &refused) == E_INVALIDARG && !refused);
    bad.SampleDesc.Count = 1;
    UINT zeros[4] = {0};
    D3D11_SUBRESOURCE_DATA initial = {zeros, 1024, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &bad, &initial, &refused) == E_INVALIDARG && !refused);
    bad.Usage = D3D11_USAGE_STAGING;
    bad.BindFlags = 0;
    bad.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &bad, NULL, &refused) == E_INVALIDARG && !refused);
    EXPECT(d2->lpVtbl->CheckMultisampleQualityLevels1(d2, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, &levels) == S_OK && levels == 1);
    EXPECT(d2->lpVtbl->CheckMultisampleQualityLevels1(d2, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 1, &levels) == S_OK && levels == 0);

    pool = buffer(4 << 16, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_TILE_POOL);
    EXPECT(pool);

    /* GetResourceTiling. */
    ID3D11Texture2D *big = texture(512, 10, D3D11_RESOURCE_MISC_TILED, D3D11_BIND_SHADER_RESOURCE);
    EXPECT(big);
    UINT total = 0, count = 10;
    D3D11_PACKED_MIP_DESC packed;
    D3D11_TILE_SHAPE shape;
    D3D11_SUBRESOURCE_TILING tilings[10];
    d2->lpVtbl->GetResourceTiling(d2, (ID3D11Resource *)big, &total, &packed, &shape, &count, 0, tilings);
    EXPECT(total == 22 && packed.NumStandardMips == 3 && packed.NumPackedMips == 7 && packed.NumTilesForPackedMips == 1 &&
           packed.StartTileIndexInOverallResource == 21);
    EXPECT(shape.WidthInTexels == 128 && shape.HeightInTexels == 128 && shape.DepthInTexels == 1 && count == 10);
    EXPECT(tilings[0].WidthInTiles == 4 && tilings[0].HeightInTiles == 4 && tilings[0].StartTileIndexInOverallResource == 0);
    EXPECT(tilings[1].WidthInTiles == 2 && tilings[1].StartTileIndexInOverallResource == 16 && tilings[2].StartTileIndexInOverallResource == 20);
    EXPECT(tilings[3].StartTileIndexInOverallResource == D3D11_PACKED_TILE);

    /* A 2x2-tile texture: aliased, mapped and null tiles. */
    ID3D11Texture2D *t = texture(256, 1, D3D11_RESOURCE_MISC_TILED, D3D11_BIND_SHADER_RESOURCE);
    EXPECT(t);
    EXPECT(map_tile((ID3D11Resource *)t, 0, 0, 0, pool, 0, 0) == S_OK);
    EXPECT(map_tile((ID3D11Resource *)t, 1, 0, 0, pool, 0, 0) == S_OK);
    EXPECT(map_tile((ID3D11Resource *)t, 1, 1, 0, pool, 0, 1) == S_OK);
    EXPECT(map_tile((ID3D11Resource *)t, 0, 1, 0, NULL, D3D11_TILE_RANGE_NULL, 0) == S_OK);
    EXPECT(map_tile((ID3D11Resource *)t, 0, 1, 0, NULL, 0, 0) == E_INVALIDARG); /* a tile with no pool */
    static UINT data[256 * 256], back[256 * 256];
    for (UINT y = 0; y < 256; ++y)
        for (UINT x = 0; x < 256; ++x) data[y * 256 + x] = pattern(x, y);
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)t, 0, NULL, data, 256 * 4, 0);
    EXPECT(read_texture(t, 0, 256, back));
    EXPECT(quadrant_is(back, 1, 1, 1, 1));
    /* (0,0) and (1,0) share memory: both hold, texel by texel, one of their parts. */
    for (UINT y = 0; y < 128; ++y)
        for (UINT x = 0; x < 128; ++x) {
            UINT left = back[y * 256 + x], right = back[y * 256 + 128 + x];
            EXPECT(left == right && (left == pattern(x, y) || left == pattern(128 + x, y)));
        }
    EXPECT(quadrant_all(back, 0, 1, 0));

    /* CopyTiles, UpdateTiles and CopyTileMappings. */
    ID3D11Buffer *linear = buffer(1 << 16, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0);
    EXPECT(linear);
    D3D11_TILED_RESOURCE_COORDINATE at = {1, 1, 0, 0};
    D3D11_TILE_REGION_SIZE one = {.NumTiles = 1};
    ctx2->lpVtbl->CopyTiles(ctx2, (ID3D11Resource *)t, &at, &one, linear, 0, D3D11_TILE_COPY_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
    static UINT tile[128 * 128];
    EXPECT(read_buffer(linear, 1 << 16, tile));
    for (UINT y = 0; y < 128; ++y)
        for (UINT x = 0; x < 128; ++x) EXPECT(tile[y * 128 + x] == pattern(128 + x, 128 + y));
    for (UINT k = 0; k < 128 * 128; ++k) tile[k] = 0x11223344;
    ctx2->lpVtbl->UpdateTiles(ctx2, (ID3D11Resource *)t, &at, &one, tile, 0);
    EXPECT(read_texture(t, 0, 256, back) && quadrant_all(back, 1, 1, 0x11223344));
    ID3D11Texture2D *t2 = texture(256, 1, D3D11_RESOURCE_MISC_TILED, D3D11_BIND_SHADER_RESOURCE);
    D3D11_TILED_RESOURCE_COORDINATE origin = {0, 0, 0, 0};
    EXPECT(t2 && ctx2->lpVtbl->CopyTileMappings(ctx2, (ID3D11Resource *)t2, &origin, (ID3D11Resource *)t, &at, &one, 0) == S_OK);
    EXPECT(read_texture(t2, 0, 256, back) && quadrant_all(back, 0, 0, 0x11223344) && quadrant_all(back, 1, 1, 0));
    /* Another pool: the second texture's tiles of the first pool are unmapped first. */
    ID3D11Buffer *pool2 = buffer(1 << 16, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_TILE_POOL);
    EXPECT(pool2 && map_tile((ID3D11Resource *)t2, 1, 1, 0, pool2, 0, 0) == S_OK);
    EXPECT(read_texture(t2, 0, 256, back) && quadrant_all(back, 0, 0, 0));
    pool2->lpVtbl->Release(pool2);

    /* The tail. */
    EXPECT(map_tile((ID3D11Resource *)big, 0, 0, 3, pool, 0, 2) == S_OK);
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)big, 5, NULL, data, 256 * 4, 0);
    static UINT small[16 * 16];
    EXPECT(read_texture(big, 5, 16, small));
    for (UINT y = 0; y < 16; ++y)
        for (UINT x = 0; x < 16; ++x) EXPECT(small[y * 16 + x] == pattern(x, y));
    /* CopyTiles of the tail: its levels one after another from 16-byte boundaries, level 5 after 3 (64x64) and 4 (32x32). */
    D3D11_TILED_RESOURCE_COORDINATE tail = {0, 0, 0, 3};
    ctx2->lpVtbl->CopyTiles(ctx2, (ID3D11Resource *)big, &tail, &one, linear, 0, D3D11_TILE_COPY_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
    EXPECT(read_buffer(linear, 1 << 16, tile));
    for (UINT y = 0; y < 16; ++y)
        for (UINT x = 0; x < 16; ++x) EXPECT(tile[(64 * 64 + 32 * 32) + y * 16 + x] == pattern(x, y));

    /* Pool sizes. */
    EXPECT(ctx2->lpVtbl->ResizeTilePool(ctx2, pool, 8 << 16) == S_OK);
    EXPECT(map_tile((ID3D11Resource *)t, 0, 1, 0, pool, 0, 6) == S_OK);
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)t, 0, NULL, data, 256 * 4, 0);
    EXPECT(read_texture(t, 0, 256, back) && quadrant_is(back, 0, 1, 0, 1) && quadrant_is(back, 1, 1, 1, 1));
    EXPECT(ctx2->lpVtbl->ResizeTilePool(ctx2, pool, 1000) == E_INVALIDARG);
    EXPECT(ctx2->lpVtbl->ResizeTilePool(ctx2, pool, 4 << 16) == S_OK);
    EXPECT(map_tile((ID3D11Resource *)t, 0, 1, 0, pool, 0, 5) == E_INVALIDARG);
    /* A deferred context's tile calls, which ExecuteCommandList replays. */
    ID3D11DeviceContext *deferred = NULL;
    ID3D11DeviceContext2 *deferred2 = NULL;
    EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &deferred) == S_OK &&
           deferred->lpVtbl->QueryInterface(deferred, &IID_ID3D11DeviceContext2, (void **)&deferred2) == S_OK);
    ID3D11Texture2D *t3 = texture(256, 1, D3D11_RESOURCE_MISC_TILED, D3D11_BIND_SHADER_RESOURCE);
    EXPECT(t3);
    UINT flag = 0, offset = 3, single = 1;
    EXPECT(deferred2->lpVtbl->UpdateTileMappings(deferred2, (ID3D11Resource *)t3, 1, &origin, NULL, pool, 1, &flag, &offset, &single, 0) == S_OK);
    static UINT later[128 * 128];
    for (UINT k = 0; k < 128 * 128; ++k) later[k] = 0x55667788;
    deferred2->lpVtbl->UpdateTiles(deferred2, (ID3D11Resource *)t3, &origin, &one, later, 0);
    deferred2->lpVtbl->CopyTiles(deferred2, (ID3D11Resource *)t3, &origin, &one, linear, 0, D3D11_TILE_COPY_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
    ID3D11CommandList *list = NULL;
    EXPECT(deferred->lpVtbl->FinishCommandList(deferred, 0, &list) == S_OK);
    EXPECT(read_texture(t3, 0, 256, back) && quadrant_all(back, 0, 0, 0));
    ctx->lpVtbl->ExecuteCommandList(ctx, list, 0);
    EXPECT(read_texture(t3, 0, 256, back) && quadrant_all(back, 0, 0, 0x55667788) && quadrant_all(back, 1, 0, 0));
    EXPECT(read_buffer(linear, 1 << 16, tile));
    for (UINT k = 0; k < 128 * 128; ++k) EXPECT(tile[k] == 0x55667788);
    list->lpVtbl->Release(list);
    t3->lpVtbl->Release(t3);
    deferred2->lpVtbl->Release(deferred2);
    deferred->lpVtbl->Release(deferred);

    /* Residency. */
    EXPECT(map_tile((ID3D11Resource *)t, 0, 1, 0, NULL, D3D11_TILE_RANGE_NULL, 0) == S_OK);
    size_t size = 0;
    void *code = argc > 1 ? read_file(argv[1], &size) : NULL;
    EXPECT(code);
    ID3D11ComputeShader *cs = NULL;
    EXPECT(d->lpVtbl->CreateComputeShader(d, code, size, NULL, &cs) == S_OK);
    ID3D11ShaderResourceView *srv = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)t, NULL, &srv) == S_OK);
    D3D11_BUFFER_DESC od = {.ByteWidth = 64, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_UNORDERED_ACCESS,
                            .MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, .StructureByteStride = 4};
    ID3D11Buffer *results = NULL;
    ID3D11UnorderedAccessView *uav = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &od, NULL, &results) == S_OK && d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)results, NULL, &uav) == S_OK);
    ctx->lpVtbl->CSSetShader(ctx, cs, NULL, 0);
    ctx->lpVtbl->CSSetShaderResources(ctx, 0, 1, &srv);
    ctx->lpVtbl->CSSetUnorderedAccessViews(ctx, 0, 1, &uav, NULL);
    ctx->lpVtbl->Dispatch(ctx, 1, 1, 1);
    UINT o[16];
    EXPECT(read_buffer(results, 64, o));
    for (int k = 0; k < 4; ++k) {
        int resident = k != 2;
        if (o[k] != (UINT)resident || o[4 + k] != (resident ? 0xffffffffu : 0u)) fprintf(stderr, "thread %d: %u %#x %u\n", k, o[k], o[4 + k], o[8 + k]);
        EXPECT(o[k] == (UINT)resident && o[4 + k] == (resident ? 0xffffffffu : 0u));
    }

    /* A tiled buffer. */
    if (!textures_only) {
        ID3D11Buffer *b = buffer(2 << 16, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_TILED);
        EXPECT(b && map_tile((ID3D11Resource *)b, 0, 0, 0, pool, 0, 3) == S_OK);
        ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)b, 0, NULL, data, 0, 0);
        static UINT bytes[2 << 14];
        EXPECT(read_buffer(b, 2 << 16, bytes));
        for (UINT k = 0; k < (1 << 14); ++k) EXPECT(bytes[k] == data[k] && bytes[(1 << 14) + k] == 0);
        D3D11_MAPPED_SUBRESOURCE m;
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE, 0, &m) == E_INVALIDARG);
        b->lpVtbl->Release(b);
    }

    uav->lpVtbl->Release(uav);
    results->lpVtbl->Release(results);
    srv->lpVtbl->Release(srv);
    cs->lpVtbl->Release(cs);
    free(code);
    t2->lpVtbl->Release(t2);
    linear->lpVtbl->Release(linear);
    t->lpVtbl->Release(t);
    big->lpVtbl->Release(big);
    pool->lpVtbl->Release(pool);
    ctx2->lpVtbl->Release(ctx2);
    d2->lpVtbl->Release(d2);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("tiled: tier %u%s\n", (unsigned)o1.TiledResourcesTier, textures_only ? " (textures)" : "");
    return 0;
}
