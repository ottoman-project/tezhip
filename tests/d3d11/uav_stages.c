/* 11_1's UAVs on Metal: 64 slots, the output merger's seen by every graphics stage. At 11_1:
 * - a vertex stage writes u60 and a pixel stage u63, through OMSetRenderTargetsAndUnorderedAccessViews' slots 40 to 63
 *   beside a 4 x 4 target: three vertices' words and sixteen pixels' words;
 * - with a geometry stage too (the side path's merged table), it writes u40: the triangle's word;
 * - a compute stage writes u50 (CSSetUnorderedAccessViews);
 * - the getters answer the views at their slots.
 * At 11_0, slots from 8 on are not bound (the getters answer none), and slot 7 is. Host Vulkan makes no 11_1 device.
 * Shaders: uav_stages.sh. */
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
#define WORDS 16

static const char *directory = "tests/d3d11";

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/uav_stages.%s.dxbc", directory, name);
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

/* A raw buffer of WORDS zeroed words with a UAV, and its staging copy. */
struct Raw { ID3D11Buffer *buffer, *staging; ID3D11UnorderedAccessView *uav; };
static int make_raw(struct Raw *r) {
    D3D11_BUFFER_DESC bd = {4 * WORDS, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    uint32_t zeros[WORDS] = {0};
    D3D11_SUBRESOURCE_DATA data = {zeros, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &data, &r->buffer) == S_OK);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D11_UAV_DIMENSION_BUFFER,
                                           .Buffer = {0, WORDS, D3D11_BUFFER_UAV_FLAG_RAW}};
    EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)r->buffer, &ud, &r->uav) == S_OK);
    D3D11_BUFFER_DESC sd = {4 * WORDS, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &sd, NULL, &r->staging) == S_OK);
    return 0;
}

/* Reads `r` back into `out`. */
static int read_raw(struct Raw *r, uint32_t out[WORDS]) {
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)r->staging, (ID3D11Resource *)r->buffer);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)r->staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    memcpy(out, mapped.pData, 4 * WORDS);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)r->staging, 0);
    return 0;
}

static void release_raw(struct Raw *r) {
    r->uav->lpVtbl->Release(r->uav);
    r->buffer->lpVtbl->Release(r->buffer);
    r->staging->lpVtbl->Release(r->staging);
}

/* At 11_0: slots from 8 on are not bound, slot 7 is. */
static int level11_0(void) {
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &device, NULL, &context) == S_OK);
    D3D11_BUFFER_DESC bd = {64, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    ID3D11Buffer *buffer = NULL;
    EXPECT(device->lpVtbl->CreateBuffer(device, &bd, NULL, &buffer) == S_OK);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D11_UAV_DIMENSION_BUFFER,
                                           .Buffer = {0, 16, D3D11_BUFFER_UAV_FLAG_RAW}};
    ID3D11UnorderedAccessView *uav = NULL, *got = NULL;
    EXPECT(device->lpVtbl->CreateUnorderedAccessView(device, (ID3D11Resource *)buffer, &ud, &uav) == S_OK);
    context->lpVtbl->CSSetUnorderedAccessViews(context, 50, 1, &uav, NULL);
    context->lpVtbl->CSGetUnorderedAccessViews(context, 50, 1, &got);
    EXPECT(!got);
    context->lpVtbl->CSSetUnorderedAccessViews(context, 7, 1, &uav, NULL);
    context->lpVtbl->CSGetUnorderedAccessViews(context, 7, 1, &got);
    EXPECT(got == uav);
    got->lpVtbl->Release(got);
    got = NULL;
    context->lpVtbl->OMSetRenderTargetsAndUnorderedAccessViews(context, 0, NULL, NULL, 40, 1, &uav, NULL);
    context->lpVtbl->OMGetRenderTargetsAndUnorderedAccessViews(context, 0, NULL, NULL, 40, 1, &got);
    EXPECT(!got);
    context->lpVtbl->ClearState(context);
    uav->lpVtbl->Release(uav);
    buffer->lpVtbl->Release(buffer);
    context->lpVtbl->Release(context);
    EXPECT(device->lpVtbl->Release(device) == 0);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D11_TARGET");
#if defined(__linux__) || defined(HOST_LINUX)
    const int native = 1;
    (void)where;
#else
    const int native = !where || strcmp(where, "vulkan");    /* Metal; MoltenVK has none */
#endif
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;
    D3D_FEATURE_LEVEL got_level = 0;
    HRESULT made = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, &got_level, &ctx);
    if (!native) {
        EXPECT(made == DXGI_ERROR_UNSUPPORTED && !d);
        printf("uav_stages: no 11_1 on host Vulkan\n");
        return 0;
    }
    EXPECT(made == S_OK && got_level == D3D_FEATURE_LEVEL_11_1 && d->lpVtbl->GetFeatureLevel(d) == D3D_FEATURE_LEVEL_11_1);
    /* A list holding 11_1 takes it; one without stays at 11_0. */
    const D3D_FEATURE_LEVEL both[2] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, both, 2, D3D11_SDK_VERSION, NULL, &got_level, NULL) == S_FALSE &&
           got_level == D3D_FEATURE_LEVEL_11_1);
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, NULL, &got_level, NULL) == S_FALSE &&
           got_level == D3D_FEATURE_LEVEL_11_0);

    size_t sizes[4] = {0, 0, 0, 0};
    const char *names[4] = {"vs_main", "gs_main", "ps_main", "cs_main"};
    void *codes[4];
    for (int k = 0; k < 4; k++) EXPECT((codes[k] = load(names[k], &sizes[k])));
    ID3D11VertexShader *vs = NULL;
    ID3D11GeometryShader *gs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11ComputeShader *cs = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, codes[0], sizes[0], NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreateGeometryShader(d, codes[1], sizes[1], NULL, &gs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[2], sizes[2], NULL, &ps) == S_OK);
    EXPECT(d->lpVtbl->CreateComputeShader(d, codes[3], sizes[3], NULL, &cs) == S_OK);

    struct Raw vs_out, gs_out, ps_out, cs_out;
    EXPECT(!make_raw(&vs_out) && !make_raw(&gs_out) && !make_raw(&ps_out) && !make_raw(&cs_out));
    D3D11_TEXTURE2D_DESC td = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *target = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);

    /* Slots 40 to 63: u40 the geometry stage's, u60 the vertex stage's, u63 the pixel stage's. */
    ID3D11UnorderedAccessView *uavs[24] = {NULL};
    uavs[0] = gs_out.uav;
    uavs[20] = vs_out.uav;
    uavs[23] = ps_out.uav;
    ctx->lpVtbl->OMSetRenderTargetsAndUnorderedAccessViews(ctx, 1, &rtv, NULL, 40, 24, uavs, NULL);
    ID3D11UnorderedAccessView *got = NULL;
    ctx->lpVtbl->OMGetRenderTargetsAndUnorderedAccessViews(ctx, 0, NULL, NULL, 63, 1, &got);
    EXPECT(got == ps_out.uav);
    got->lpVtbl->Release(got);
    D3D11_VIEWPORT viewport = {0, 0, 4, 4, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);

    uint32_t words[WORDS];
    int wrong = 0;
    EXPECT(!read_raw(&vs_out, words));
    for (int k = 0; k < 3; k++) if (words[k] != 100u + k) { fprintf(stderr, "vertex %d: %u\n", k, words[k]); wrong++; }
    EXPECT(!read_raw(&ps_out, words));
    for (int k = 0; k < 16; k++) if (words[k] != 400u + k) { if (wrong < 8) fprintf(stderr, "pixel %d: %u\n", k, words[k]); wrong++; }
    EXPECT(!read_raw(&gs_out, words));
    EXPECT(words[0] == 0);

    /* With the geometry stage: its triangle's word, through the side path's table. */
    ctx->lpVtbl->GSSetShader(ctx, gs, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    EXPECT(!read_raw(&gs_out, words));
    if (words[0] != 200) { fprintf(stderr, "geometry: %u\n", words[0]); wrong++; }
    ctx->lpVtbl->GSSetShader(ctx, NULL, NULL, 0);

    /* The compute stage at u50. */
    ctx->lpVtbl->CSSetShader(ctx, cs, NULL, 0);
    ctx->lpVtbl->CSSetUnorderedAccessViews(ctx, 50, 1, &cs_out.uav, NULL);
    ctx->lpVtbl->CSGetUnorderedAccessViews(ctx, 50, 1, &got);
    EXPECT(got == cs_out.uav);
    got->lpVtbl->Release(got);
    ctx->lpVtbl->Dispatch(ctx, 1, 1, 1);
    EXPECT(!read_raw(&cs_out, words));
    for (int k = 0; k < 4; k++) if (words[k] != 300u + k) { fprintf(stderr, "thread %d: %u\n", k, words[k]); wrong++; }
    printf("uav_stages: %d wrong words\n", wrong);
    EXPECT(wrong == 0);

    ctx->lpVtbl->ClearState(ctx);
    release_raw(&vs_out);
    release_raw(&gs_out);
    release_raw(&ps_out);
    release_raw(&cs_out);
    rtv->lpVtbl->Release(rtv);
    target->lpVtbl->Release(target);
    vs->lpVtbl->Release(vs);
    gs->lpVtbl->Release(gs);
    ps->lpVtbl->Release(ps);
    cs->lpVtbl->Release(cs);
    for (int k = 0; k < 4; k++) free(codes[k]);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    EXPECT(!level11_0());
    printf("uav_stages: ok\n");
    return 0;
}
