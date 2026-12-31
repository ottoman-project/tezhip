/* Drawing to a texture whose other subresources, or whose depth, the same draws sample, as Direct3D 11 allows:
 * - a chain of mips, each drawn at half the texel it samples from the one above, all in one submission;
 * - depth read through a view while a read-only depth view of it tests the draw (R32_TYPELESS);
 * - R24G8_TYPELESS depth read while the depth view, read-only in depth alone, writes stencil, which a second draw tests. */
#include <tezhip/d3d11.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)
#define SIZE 16
#define LEVELS 5

static const char *directory = "tests/d3d11";
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/feedback.%s.dxbc", directory, name);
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

/* Whether every texel of `level` of an R32_FLOAT texture is `expected`. */
static int check(ID3D11Texture2D *texture, UINT level, UINT size, float expected, const char *what) {
    D3D11_TEXTURE2D_DESC td = {size, size, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    ID3D11Texture2D *staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    ctx->lpVtbl->CopySubresourceRegion(ctx, (ID3D11Resource *)staging, 0, 0, 0, 0, (ID3D11Resource *)texture, level, NULL);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    int failed = 0;
    for (UINT y = 0; y < size && !failed; ++y) {
        const float *row = (const float *)((const char *)mapped.pData + y * mapped.RowPitch);
        for (UINT x = 0; x < size && !failed; ++x) {
            if (fabsf(row[x] - expected) <= 1e-4f) continue;
            fprintf(stderr, "%s: (%u, %u) is %g, expected %g\n", what, x, y, row[x], expected);
            failed = 1;
        }
    }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    staging->lpVtbl->Release(staging);
    return failed;
}

static void viewport(UINT size) {
    const D3D11_VIEWPORT v = {0, 0, (float)size, (float)size, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &v);
}

static int mips(ID3D11PixelShader *half) {
    D3D11_TEXTURE2D_DESC td = {SIZE, SIZE, LEVELS, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT,
        D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Texture2D *texture = NULL;
    ID3D11RenderTargetView *rtvs[LEVELS] = {0};
    ID3D11ShaderResourceView *srvs[LEVELS] = {0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &texture) == S_OK);
    for (UINT k = 0; k < LEVELS; ++k) {
        D3D11_RENDER_TARGET_VIEW_DESC rd = {.Format = td.Format, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D, .Texture2D = {k}};
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {.Format = td.Format, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, .Texture2D = {k, 1}};
        EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)texture, &rd, &rtvs[k]) == S_OK);
        EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)texture, &sd, &srvs[k]) == S_OK);
    }
    const float one[4] = {1, 1, 1, 1};
    ID3D11ShaderResourceView *none = NULL;
    ctx->lpVtbl->PSSetShader(ctx, half, NULL, 0);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtvs[0], one);
    for (UINT k = 1; k < LEVELS; ++k) {
        ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &none);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtvs[k], NULL);
        ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &srvs[k - 1]);
        viewport(SIZE >> k);
        ctx->lpVtbl->Draw(ctx, 3, 0);
    }
    for (UINT k = 0; k < LEVELS; ++k) if (check(texture, k, SIZE >> k, 1.0f / (float)(1 << k), "mips")) return 1;
    ctx->lpVtbl->ClearState(ctx);
    for (UINT k = 0; k < LEVELS; ++k) { rtvs[k]->lpVtbl->Release(rtvs[k]); srvs[k]->lpVtbl->Release(srvs[k]); }
    texture->lpVtbl->Release(texture);
    return 0;
}

static int depths(ID3D11PixelShader *reads, int stencil) {
    const char *what = stencil ? "depth read, stencil written" : "read-only depth";
    D3D11_TEXTURE2D_DESC td = {SIZE, SIZE, 1, 1, stencil ? DXGI_FORMAT_R24G8_TYPELESS : DXGI_FORMAT_R32_TYPELESS, {1, 0},
        D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Texture2D *depth = NULL, *color = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &depth) == S_OK);
    td.Format = DXGI_FORMAT_R32_FLOAT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &color) == S_OK);
    D3D11_DEPTH_STENCIL_VIEW_DESC dd = {.Format = stencil ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_D32_FLOAT,
        .ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D};
    ID3D11DepthStencilView *writes = NULL, *holds = NULL;
    EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)depth, &dd, &writes) == S_OK);
    dd.Flags = D3D11_DSV_READ_ONLY_DEPTH;
    EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)depth, &dd, &holds) == S_OK);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {.Format = stencil ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_R32_FLOAT,
        .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, .Texture2D = {0, 1}};
    ID3D11ShaderResourceView *srv = NULL, *bound = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)depth, &sd, &srv) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)color, NULL, &rtv) == S_OK);
    /* Passes where 0.5 is below the depth; with stencil, where it is as the reference, which it then increments. */
    D3D11_DEPTH_STENCIL_DESC state = {.DepthEnable = 1, .DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, .DepthFunc = D3D11_COMPARISON_LESS,
        .StencilEnable = stencil, .StencilReadMask = 0xff, .StencilWriteMask = 0xff,
        .FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_INCR, D3D11_COMPARISON_EQUAL},
        .BackFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_INCR, D3D11_COMPARISON_EQUAL}};
    ID3D11DepthStencilState *tests = NULL;
    EXPECT(d->lpVtbl->CreateDepthStencilState(d, &state, &tests) == S_OK);
    const float zero[4] = {0, 0, 0, 0};
    viewport(SIZE);
    ctx->lpVtbl->PSSetShader(ctx, reads, NULL, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, holds);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &srv);
    ctx->lpVtbl->PSGetShaderResources(ctx, 0, 1, &bound);
    EXPECT(bound == srv);
    bound->lpVtbl->Release(bound);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, zero);
    ctx->lpVtbl->ClearDepthStencilView(ctx, writes, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.75f, 0);
    ctx->lpVtbl->OMSetDepthStencilState(ctx, tests, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    if (check(color, 0, SIZE, 0.75f, what)) return 1;
    /* The stencil the draw wrote refuses 0 and takes 1. */
    if (stencil) {
        ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, zero);
        ctx->lpVtbl->Draw(ctx, 3, 0);
        if (check(color, 0, SIZE, 0, "stencil 0")) return 1;
        ctx->lpVtbl->OMSetDepthStencilState(ctx, tests, 1);
        ctx->lpVtbl->Draw(ctx, 3, 0);
        if (check(color, 0, SIZE, 0.75f, "stencil 1")) return 1;
    }
    /* Nearer depth, cleared and tested again through the same views. */
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, zero);
    ctx->lpVtbl->ClearDepthStencilView(ctx, writes, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.25f, 1);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    if (check(color, 0, SIZE, 0, "nearer depth")) return 1;
    ctx->lpVtbl->ClearState(ctx);
    tests->lpVtbl->Release(tests);
    rtv->lpVtbl->Release(rtv);
    srv->lpVtbl->Release(srv);
    holds->lpVtbl->Release(holds);
    writes->lpVtbl->Release(writes);
    color->lpVtbl->Release(color);
    depth->lpVtbl->Release(depth);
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
    ID3D11PixelShader *half = NULL, *reads = NULL;
    code = load("ps_half", &n);
    EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &half) == S_OK);
    free(code);
    code = load("ps_depth", &n);
    EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &reads) == S_OK);
    free(code);
    for (int k = 0; k < 3; ++k) {
        ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
        if (k == 0 ? mips(half) : depths(reads, k == 2)) return 1;
    }
    half->lpVtbl->Release(half);
    reads->lpVtbl->Release(reads);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("feedback: ok\n");
    return 0;
}
