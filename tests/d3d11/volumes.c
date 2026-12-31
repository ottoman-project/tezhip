/* D3D11 1D and 3D textures (volumes.hlsl):
 * - a 4x4x4 RGBA8 3D texture of 2 levels from initial data with slice pitches, read back through a
 *   staging copy; a region of it copied at a depth offset; a box of it updated;
 * - an 8-texel 1D texture of 2 layers, read back;
 * - a compute shader loading from a 3D view and a 1D array view and writing a 3D UAV;
 * - a render target view of a depth slice, cleared, which changes that slice alone.
 * Every texel read back is checked. */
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

enum { SIDE = 4 };

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

/* The byte at (x, y, z) of level `level`, channel k. */
static unsigned char texel(unsigned level, unsigned x, unsigned y, unsigned z, unsigned k) {
    return (unsigned char)(level * 97 + z * 31 + y * 13 + x * 5 + k + 1);
}

static ID3D11Texture3D *volume(D3D11_USAGE usage, UINT bind, const D3D11_SUBRESOURCE_DATA *data) {
    D3D11_TEXTURE3D_DESC desc = {.Width = SIDE, .Height = SIDE, .Depth = SIDE, .MipLevels = 2, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .Usage = usage, .BindFlags = bind, .CPUAccessFlags = usage == D3D11_USAGE_STAGING ? D3D11_CPU_ACCESS_READ : 0};
    ID3D11Texture3D *t = NULL;
    return d->lpVtbl->CreateTexture3D(d, &desc, data, &t) == S_OK ? t : NULL;
}

/* Reads level `level` of `t` through a staging copy and compares each texel with `expected`. */
static int check_volume(ID3D11Texture3D *t, unsigned level, unsigned char (*expected)(unsigned, unsigned, unsigned, unsigned, unsigned)) {
    ID3D11Texture3D *staging = volume(D3D11_USAGE_STAGING, 0, NULL);
    EXPECT(staging);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)t);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, level, D3D11_MAP_READ, 0, &mapped) == S_OK);
    unsigned side = SIDE >> level;
    for (unsigned z = 0; z < side; z++)
        for (unsigned y = 0; y < side; y++)
            for (unsigned x = 0; x < side; x++)
                for (unsigned k = 0; k < 4; k++) {
                    unsigned char got = ((const unsigned char *)mapped.pData)[z * mapped.DepthPitch + y * mapped.RowPitch + x * 4 + k];
                    if (got != expected(level, x, y, z, k)) {
                        fprintf(stderr, "level %u (%u, %u, %u) byte %u: %u, expected %u\n", level, x, y, z, k, got, expected(level, x, y, z, k));
                        return 1;
                    }
                }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, level);
    staging->lpVtbl->Release(staging);
    return 0;
}

/* After the region copy and update: level 0's slice 3 took slice 0's 2x2 corner at (1, 1); its
 * (0..2, 0..2) box of slice 1 took the update's bytes. */
static unsigned char edited(unsigned level, unsigned x, unsigned y, unsigned z, unsigned k) {
    if (level == 0 && z == 3 && x >= 1 && x < 3 && y >= 1 && y < 3) return texel(0, x - 1, y - 1, 0, k);
    if (level == 0 && z == 1 && x < 2 && y < 2) return (unsigned char)(200 + y * 2 + x + k);
    return texel(level, x, y, z, k);
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);

    /* Initial data, rows padded to 20 bytes and slices to 100. */
    static unsigned char storage[2][SIDE * 100];
    D3D11_SUBRESOURCE_DATA data[2];
    for (unsigned l = 0; l < 2; l++) {
        unsigned side = SIDE >> l;
        for (unsigned z = 0; z < side; z++)
            for (unsigned y = 0; y < side; y++)
                for (unsigned x = 0; x < side; x++)
                    for (unsigned k = 0; k < 4; k++) storage[l][z * 100 + y * 20 + x * 4 + k] = texel(l, x, y, z, k);
        data[l] = (D3D11_SUBRESOURCE_DATA){.pSysMem = storage[l], .SysMemPitch = 20, .SysMemSlicePitch = 100};
    }
    ID3D11Texture3D *v = volume(D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET, data);
    EXPECT(v);
    D3D11_TEXTURE3D_DESC got_desc;
    v->lpVtbl->GetDesc(v, &got_desc);
    EXPECT(got_desc.Depth == SIDE && got_desc.MipLevels == 2);
    D3D11_RESOURCE_DIMENSION dimension;
    v->lpVtbl->GetType(v, &dimension);
    EXPECT(dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D);
    if (check_volume(v, 0, texel) || check_volume(v, 1, texel)) return 1;

    /* A 2x2x1 region of slice 0 copied to (1, 1, 3); a 2x2x1 box at slice 1 updated. */
    D3D11_BOX from = {0, 0, 0, 2, 2, 1};
    ID3D11Texture3D *copy = volume(D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, data);
    EXPECT(copy);
    ctx->lpVtbl->CopySubresourceRegion(ctx, (ID3D11Resource *)v, 0, 1, 1, 3, (ID3D11Resource *)copy, 0, &from);
    unsigned char update[2][2][4];
    for (unsigned y = 0; y < 2; y++)
        for (unsigned x = 0; x < 2; x++)
            for (unsigned k = 0; k < 4; k++) update[y][x][k] = (unsigned char)(200 + y * 2 + x + k);
    D3D11_BOX box = {0, 0, 1, 2, 2, 2};
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)v, 0, &box, update, 8, 16);
    if (check_volume(v, 0, edited) || check_volume(v, 1, texel)) return 1;

    /* A 1D array: 8 texels, 2 layers, R32G32B32A32_FLOAT, texel x of layer l (x + 10l, 1, 2, 3). */
    float strip_data[2][8][4];
    for (int l = 0; l < 2; l++)
        for (int x = 0; x < 8; x++) strip_data[l][x][0] = (float)(x + 10 * l), strip_data[l][x][1] = 1, strip_data[l][x][2] = 2, strip_data[l][x][3] = 3;
    D3D11_SUBRESOURCE_DATA strip_init[2] = {{strip_data[0], 0, 0}, {strip_data[1], 0, 0}};
    D3D11_TEXTURE1D_DESC sd = {.Width = 8, .MipLevels = 1, .ArraySize = 2, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                               .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    ID3D11Texture1D *strip = NULL, *strip_staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture1D(d, &sd, strip_init, &strip) == S_OK);
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture1D(d, &sd, NULL, &strip_staging) == S_OK);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)strip_staging, (ID3D11Resource *)strip);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)strip_staging, 1, D3D11_MAP_READ, 0, &mapped) == S_OK);
    EXPECT(memcmp(mapped.pData, strip_data[1], sizeof(strip_data[1])) == 0);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)strip_staging, 1);

    /* The compute shader reads both views and writes the volume through a UAV. */
    size_t size;
    FILE *f = NULL;
    char path[1024];
    snprintf(path, sizeof(path), "%s/volumes.cs_main.dxbc", directory);
    EXPECT((f = fopen(path, "rb")));
    fseek(f, 0, SEEK_END);
    size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *code = malloc(size);
    EXPECT(fread(code, 1, size, f) == size);
    fclose(f);
    ID3D11ComputeShader *cs = NULL;
    EXPECT(d->lpVtbl->CreateComputeShader(d, code, size, NULL, &cs) == S_OK);
    ID3D11ShaderResourceView *views[2] = {NULL};
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)copy, NULL, &views[0]) == S_OK);
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)strip, NULL, &views[1]) == S_OK);
    D3D11_SHADER_RESOURCE_VIEW_DESC view_desc;
    views[1]->lpVtbl->GetDesc(views[1], &view_desc);
    EXPECT(view_desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE1DARRAY && view_desc.Texture1DArray.ArraySize == 2);
    D3D11_BUFFER_DESC bd = {.ByteWidth = 32, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_UNORDERED_ACCESS};
    ID3D11Buffer *values = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &values) == S_OK);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .ViewDimension = D3D11_UAV_DIMENSION_BUFFER};
    ud.Buffer.NumElements = 2;
    ID3D11UnorderedAccessView *uavs[2] = {NULL};
    EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)values, &ud, &uavs[0]) == S_OK);
    EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)v, NULL, &uavs[1]) == S_OK);
    ctx->lpVtbl->CSSetShader(ctx, cs, NULL, 0);
    ctx->lpVtbl->CSSetShaderResources(ctx, 0, 2, views);
    ctx->lpVtbl->CSSetUnorderedAccessViews(ctx, 0, 2, uavs, NULL);
    ctx->lpVtbl->Dispatch(ctx, 1, 1, 1);
    bd.Usage = D3D11_USAGE_STAGING;
    bd.BindFlags = 0;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer *values_staging = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &values_staging) == S_OK);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)values_staging, (ID3D11Resource *)values);
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)values_staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const float *loaded = mapped.pData;
    for (int k = 0; k < 4; k++) EXPECT(loaded[k] == texel(0, 1, 2, 3, (unsigned)k) / 255.0f);
    EXPECT(loaded[4] == 15 && loaded[5] == 1 && loaded[6] == 2 && loaded[7] == 3);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)values_staging, 0);

    /* A render target view of one depth slice: cleared to (255, 0, 0, 255), which slice 2
       alone takes. */
    D3D11_RENDER_TARGET_VIEW_DESC rd = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE3D};
    rd.Texture3D.MipSlice = 0;
    rd.Texture3D.FirstWSlice = 2;
    rd.Texture3D.WSize = 1;
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)v, &rd, &rtv) == S_OK && rtv);
    const float red[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, red);
    rtv->lpVtbl->Release(rtv);

    /* The UAV's write landed at (2, 1, 3), the rest as it was. */
    ID3D11Texture3D *staging = volume(D3D11_USAGE_STAGING, 0, NULL);
    EXPECT(staging);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)v);
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const unsigned char *bytes = mapped.pData;
    for (unsigned z = 0; z < SIDE; z++)
        for (unsigned y = 0; y < SIDE; y++)
            for (unsigned x = 0; x < SIDE; x++) {
                const unsigned char *p = bytes + z * mapped.DepthPitch + y * mapped.RowPitch + x * 4;
                if (z == 3 && x == 2 && y == 1) {
                    /* 0.25, 0.5 and 0.75, to within the unit D3D11's conversion allows. */
                    EXPECT(p[0] - 63u <= 1 && p[1] - 127u <= 1 && p[2] - 191u <= 1 && p[3] == 255);
                } else if (z == 2) {
                    EXPECT(p[0] == 255 && p[1] == 0 && p[2] == 0 && p[3] == 255);
                } else {
                    for (unsigned k = 0; k < 4; k++) EXPECT(p[k] == edited(0, x, y, z, k));
                }
            }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    printf("volumes: ok\n");
    return 0;
}
