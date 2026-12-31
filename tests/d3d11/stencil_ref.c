/* A pixel stage's stencil reference (SV_StencilRef; OPTIONS2's PSSpecifiedStencilRefSupported) on
 * Metal at 11_0, over a 4 x 4 D24_UNORM_S8_UINT target:
 * - a pass writing references 0xa5 on the left half and 0x5a on the right, with the stencil op REPLACE and the
 *   pipeline's reference 1, which the shader's replaces;
 * - passes testing EQUAL 0xa5 and EQUAL 0x5a draw green on exactly their halves;
 * - the same pixel stage draws its colour with no depth-stencil view, and with a D32_FLOAT one (no stencil to write).
 * Host Vulkan answers PSSpecifiedStencilRefSupported with 0. Shaders: stencil_ref.sh. */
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
#define SIDE 4
#define GREEN 0xff00ff00u
#define RED 0xff0000ffu
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

static const char *directory = "tests/d3d11";
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
static ID3D11Texture2D *color, *staging;
static ID3D11RenderTargetView *rtv;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/stencil_ref.%s.dxbc", directory, name);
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

/* How many texels of columns [from, to) hold `value`. */
static int count(uint32_t value, unsigned from, unsigned to) {
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)color);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) != S_OK) return -1;
    int n = 0;
    for (unsigned y = 0; y < SIDE; y++)
        for (unsigned x = from; x < to; x++)
            if (((const uint32_t *)((const uint8_t *)mapped.pData + y * mapped.RowPitch))[x] == value) n++;
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    return n;
}

static ID3D11DepthStencilState *stencil_state(D3D11_COMPARISON_FUNC func, D3D11_STENCIL_OP pass) {
    D3D11_DEPTH_STENCILOP_DESC face = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, pass, func};
    D3D11_DEPTH_STENCIL_DESC desc = {FALSE, D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_ALWAYS, TRUE, 0xff, 0xff, face, face};
    ID3D11DepthStencilState *state = NULL;
    d->lpVtbl->CreateDepthStencilState(d, &desc, &state);
    return state;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D11_TARGET");
    const int metal = !where || strcmp(where, "vulkan");
    const D3D_FEATURE_LEVEL level = metal ? D3D_FEATURE_LEVEL_11_0 : TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    D3D11_FEATURE_DATA_D3D11_OPTIONS2 options2;
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS2, &options2, sizeof(options2)) == S_OK);
    EXPECT(!options2.PSSpecifiedStencilRefSupported == !metal);
    if (!metal) {
        ctx->lpVtbl->Release(ctx);
        EXPECT(d->lpVtbl->Release(d) == 0);
        printf("stencil_ref: none on host Vulkan\n");
        return 0;
    }

    const char *names[3] = {"vs_main", "ps_ref", "ps_green"};
    size_t sizes[3];
    void *codes[3];
    for (int k = 0; k < 3; k++) EXPECT((codes[k] = load(names[k], &sizes[k])));
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps_ref = NULL, *ps_green = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, codes[0], sizes[0], NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[1], sizes[1], NULL, &ps_ref) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[2], sizes[2], NULL, &ps_green) == S_OK);
    const uint32_t references[4] = {0xa5, 0x5a, 0, 0};
    D3D11_BUFFER_DESC cd = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA cdata = {references, 0, 0};
    ID3D11Buffer *cb = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &cd, &cdata, &cb) == S_OK);

    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &color) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)color, NULL, &rtv) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    D3D11_TEXTURE2D_DESC dd = {SIDE, SIDE, 1, 1, DXGI_FORMAT_D24_UNORM_S8_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    ID3D11Texture2D *depth = NULL, *depth_only = NULL;
    ID3D11DepthStencilView *dsv = NULL, *dsv_only = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &dd, NULL, &depth) == S_OK);
    EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)depth, NULL, &dsv) == S_OK);
    dd.Format = DXGI_FORMAT_D32_FLOAT;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &dd, NULL, &depth_only) == S_OK);
    EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)depth_only, NULL, &dsv_only) == S_OK);
    ID3D11DepthStencilState *replace = stencil_state(D3D11_COMPARISON_ALWAYS, D3D11_STENCIL_OP_REPLACE);
    ID3D11DepthStencilState *equal = stencil_state(D3D11_COMPARISON_EQUAL, D3D11_STENCIL_OP_KEEP);
    EXPECT(replace && equal);

    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &cb);
    const float black[4] = {0, 0, 0, 0};
    int wrong = 0;

    /* The references the shader chooses, over the pipeline's 1. */
    ctx->lpVtbl->ClearDepthStencilView(ctx, dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, dsv);
    ctx->lpVtbl->OMSetDepthStencilState(ctx, replace, 1);
    ctx->lpVtbl->PSSetShader(ctx, ps_ref, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    int red = count(RED, 0, SIDE);
    /* Each half's reference, tested. */
    ctx->lpVtbl->PSSetShader(ctx, ps_green, NULL, 0);
    const unsigned tested[2] = {0xa5, 0x5a};
    int left[2], right[2];
    for (int k = 0; k < 2; k++) {
        ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
        ctx->lpVtbl->OMSetDepthStencilState(ctx, equal, tested[k]);
        ctx->lpVtbl->Draw(ctx, 3, 0);
        left[k] = count(GREEN, 0, SIDE / 2);
        right[k] = count(GREEN, SIDE / 2, SIDE);
    }
    printf("stencil_ref: written %d red; EQUAL 0xa5 left %d right %d, EQUAL 0x5a left %d right %d\n", red, left[0], right[0], left[1], right[1]);
    if (red != SIDE * SIDE || left[0] != SIDE * SIDE / 2 || right[0] != 0 || left[1] != 0 || right[1] != SIDE * SIDE / 2) wrong++;

    /* No stencil to write: no depth-stencil view, and a depth-only one. */
    ctx->lpVtbl->OMSetDepthStencilState(ctx, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps_ref, NULL, 0);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    int unbound = count(RED, 0, SIDE);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
    ctx->lpVtbl->ClearDepthStencilView(ctx, dsv_only, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, dsv_only);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    int depth_alone = count(RED, 0, SIDE);
    printf("stencil_ref: without a stencil, %d red with no view, %d with a depth-only one\n", unbound, depth_alone);
    if (unbound != SIDE * SIDE || depth_alone != SIDE * SIDE) wrong++;
    EXPECT(wrong == 0);

    ctx->lpVtbl->ClearState(ctx);
    replace->lpVtbl->Release(replace);
    equal->lpVtbl->Release(equal);
    dsv->lpVtbl->Release(dsv);
    dsv_only->lpVtbl->Release(dsv_only);
    depth->lpVtbl->Release(depth);
    depth_only->lpVtbl->Release(depth_only);
    rtv->lpVtbl->Release(rtv);
    color->lpVtbl->Release(color);
    staging->lpVtbl->Release(staging);
    cb->lpVtbl->Release(cb);
    vs->lpVtbl->Release(vs);
    ps_ref->lpVtbl->Release(ps_ref);
    ps_green->lpVtbl->Release(ps_green);
    for (int k = 0; k < 3; k++) free(codes[k]);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("stencil_ref: ok\n");
    return 0;
}
