/* Depth-stencil contents read through views of one aspect (aspects.hlsl), as vkd3d's stencil test
 * reads them: for each depth-stencil family (D32_FLOAT_S8X24_UINT, and D24_UNORM_S8_UINT, which
 * Tezhip makes as D32S8), a depth-stencil texture is cleared to depth 0.25 and stencil 0x5a and
 * copied whole into textures bound only as shader resources: one in the stencil aspect's format
 * (X32_TYPELESS_G8X24_UINT, X24_TYPELESS_G8_UINT) and one in the family's typeless format, viewed
 * as depth (R32_FLOAT_X8X24_TYPELESS, R24_UNORM_X8_TYPELESS). The pixel shader reads stencil in
 * green, as D3D11 gives it, and in red, and depth in red. Also refused: an aspect's format bound as
 * a render target, depth-stencil target or UAV.
 * D16 clears round to the nearest step, as Direct3D converts floats to UNORM, where Apple GPUs truncate
 * (native/metal/renderer.h's tezhip_depth_clear): 256 slices of a D16 array are cleared to values 0.3 and
 * 0.7 of a step past multiples of 257 steps, and 0.5 and 0.25, and read back. */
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

static void *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/aspects.%s.dxbc", directory, name);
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

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static ID3D11Texture2D *texture(DXGI_FORMAT format, UINT bind) {
    D3D11_TEXTURE2D_DESC desc = {4, 4, 1, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0};
    ID3D11Texture2D *t = NULL;
    return d->lpVtbl->CreateTexture2D(d, &desc, NULL, &t) == S_OK ? t : NULL;
}

/* One family: its depth-stencil format, its typeless format, and its depth and stencil views'. */
static int family(DXGI_FORMAT depth_stencil, DXGI_FORMAT typeless, DXGI_FORMAT depth_view, DXGI_FORMAT stencil_view,
    ID3D11VertexShader *vs, ID3D11PixelShader *ps) {
    ID3D11Texture2D *target = texture(depth_stencil, D3D11_BIND_DEPTH_STENCIL);
    ID3D11Texture2D *stencil = texture(stencil_view, D3D11_BIND_SHADER_RESOURCE);
    ID3D11Texture2D *depth = texture(typeless, D3D11_BIND_SHADER_RESOURCE);
    EXPECT(target && stencil && depth);
    /* An aspect's format is read only. */
    EXPECT(!texture(stencil_view, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET));
    EXPECT(!texture(stencil_view, D3D11_BIND_DEPTH_STENCIL));
    EXPECT(!texture(depth_view, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS));

    ID3D11DepthStencilView *dsv = NULL;
    EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)target, NULL, &dsv) == S_OK);
    ctx->lpVtbl->ClearDepthStencilView(ctx, dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.25f, 0x5a);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)stencil, (ID3D11Resource *)target);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)depth, (ID3D11Resource *)target);

    /* The stencil texture's own view, and a depth view of the typeless one. */
    ID3D11ShaderResourceView *views[2] = {NULL, NULL};
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)stencil, NULL, &views[0]) == S_OK);
    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {.Format = depth_view, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D};
    vd.Texture2D.MipLevels = 1;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)depth, &vd, &views[1]) == S_OK);

    ID3D11Texture2D *color = texture(DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_RENDER_TARGET);
    D3D11_TEXTURE2D_DESC sd = {4, 4, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    ID3D11Texture2D *staging = NULL;
    EXPECT(color && d->lpVtbl->CreateTexture2D(d, &sd, NULL, &staging) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)color, NULL, &rtv) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    D3D11_VIEWPORT viewport = {0, 0, 4, 4, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 2, views);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)color);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            const float *p = (const float *)((const char *)mapped.pData + y * mapped.RowPitch) + 4 * x;
            if (p[0] != 0x5a || p[1] != 0x5a || p[2] != 0.25f || p[3] != 1) {
                fprintf(stderr, "format %d, pixel (%d, %d): (%g, %g, %g, %g), expected (90, 90, 0.25, 1)\n", depth_stencil, x, y,
                        p[0], p[1], p[2], p[3]);
                return 1;
            }
        }
    }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    color->lpVtbl->Release(color);
    views[0]->lpVtbl->Release(views[0]);
    views[1]->lpVtbl->Release(views[1]);
    dsv->lpVtbl->Release(dsv);
    depth->lpVtbl->Release(depth);
    stencil->lpVtbl->Release(stencil);
    target->lpVtbl->Release(target);
    return 0;
}

static int d16_clears(void) {
    enum { slices = 256 };
    D3D11_TEXTURE2D_DESC td = {4, 4, 1, slices, DXGI_FORMAT_R16_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT,
                               D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Texture2D *texture = NULL, *staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &texture) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    unsigned expected[slices];
    for (unsigned i = 0; i < slices; ++i) {
        float value;
        if (i == slices - 2) { value = 0.5f; expected[i] = 32768; }
        else if (i == slices - 1) { value = 0.25f; expected[i] = 16384; }
        else {
            const unsigned step = (i / 2) * 257;
            value = (float)((step + (i % 2 ? 0.7 : 0.3)) / 65535.0);
            expected[i] = step + i % 2;
        }
        D3D11_DEPTH_STENCIL_VIEW_DESC dd;
        memset(&dd, 0, sizeof(dd));
        dd.Format = DXGI_FORMAT_D16_UNORM;
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        dd.Texture2DArray.FirstArraySlice = i;
        dd.Texture2DArray.ArraySize = 1;
        ID3D11DepthStencilView *view = NULL;
        EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)texture, &dd, &view) == S_OK);
        ctx->lpVtbl->ClearDepthStencilView(ctx, view, D3D11_CLEAR_DEPTH, value, 0);
        view->lpVtbl->Release(view);
    }
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)texture);
    for (unsigned i = 0; i < slices; ++i) {
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, i, D3D11_MAP_READ, 0, &mapped) == S_OK);
        const unsigned got = *(const unsigned short *)mapped.pData;
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, i);
        if (got != expected[i]) {
            fprintf(stderr, "D16 slice %u: stored %u, expected %u\n", i, got, expected[i]);
            return 1;
        }
    }
    staging->lpVtbl->Release(staging);
    texture->lpVtbl->Release(texture);
    return 0;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t vn = 0, pn = 0;
    void *vcode = load(directory, "vs_main", &vn), *pcode = load(directory, "ps_main", &pn);
    EXPECT(vcode && pcode);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vcode, vn, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, pcode, pn, NULL, &ps) == S_OK);
    if (family(DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS,
               DXGI_FORMAT_X32_TYPELESS_G8X24_UINT, vs, ps)) return 1;
    if (family(DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS,
               DXGI_FORMAT_X24_TYPELESS_G8_UINT, vs, ps)) return 1;
    if (d16_clears()) return 1;
    ps->lpVtbl->Release(ps);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    free(vcode);
    free(pcode);
    printf("aspects: ok\n");
    return 0;
}
