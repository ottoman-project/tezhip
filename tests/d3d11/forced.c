/* Forced sample counts and conservative rasterization on Metal, through grown triangles: two
 * triangles (a sliver under a pixel tall, and one with w of 2 and 1) drawn over 32 x 32 pixels four ways at 11_1, each
 * checked against the exact answer:
 * - plainly, an attribute in a float target's red;
 * - conservatively (CreateRasterizerState2, tier 1): exactly the pixels whose squares the triangles touch, the attribute
 *   within 1e-3 of the plain draw's where both drew;
 * - at a forced count of 8 into the single-sampled target (target-independent rasterization), the coverage input's
 *   samples counted in red: each pixel's count of Direct3D's 8 standard positions inside its triangle;
 * - with no targets at forced counts of 4 and 16 (UAV-only rendering), the count stored to a UAV at the pixel (at 16,
 *   give or take the samples within 1/256 of a pixel of an edge, the grid GPUs round vertices to).
 * Creation: counts of 3, and 16 below 11_1, are refused; GetDesc1 and GetDesc2 report what was made; OPTIONS'
 * UAVOnlyRenderingForcedSampleCount and OPTIONS2's conservative tier answer 1. Host Vulkan has neither and refuses
 * both. Shaders: forced.sh. */
#include <tezhip/d3d11.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__) || defined(HOST_LINUX)
#define CONSERVATIVE_TIER D3D11_CONSERVATIVE_RASTERIZATION_TIER_2
#else
#define CONSERVATIVE_TIER D3D11_CONSERVATIVE_RASTERIZATION_TIER_1
#endif
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)
#define SIDE 32
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

static const char *directory = "tests/d3d11";

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/forced.%s.dxbc", directory, name);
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

/* Two triangles, clip-space positions and an attribute. */
static const float triangles[2][3][5] = {
    {{-0.9f, -0.80f, 0, 1, 0}, {0.9f, -0.78f, 0, 1, 1}, {-0.9f, -0.77f, 0, 1, 0}},
    {{-1.6f, 1.6f, 0, 2, 0}, {0.4f, 0.2f, 0, 1, 1}, {-0.6f, -0.2f, 0, 1, 0.5f}},
};

/* Triangle t in pixels. */
static void screen(int t, float s[3][2]) {
    for (int k = 0; k < 3; k++) {
        float w = triangles[t][k][3];
        s[k][0] = (triangles[t][k][0] / w * 0.5f + 0.5f) * SIDE;
        s[k][1] = (0.5f - triangles[t][k][1] / w * 0.5f) * SIDE;
    }
}

/* Edge i of `s` (opposite corner i) as a*x + b*y + c, positive inside. */
static void edge(const float s[3][2], int i, float e[3]) {
    const float *a = s[(i + 1) % 3], *b = s[(i + 2) % 3];
    e[0] = a[1] - b[1]; e[1] = b[0] - a[0]; e[2] = a[0] * b[1] - a[1] * b[0];
    float gx = (s[0][0] + s[1][0] + s[2][0]) / 3, gy = (s[0][1] + s[1][1] + s[2][1]) / 3;
    if (e[0] * gx + e[1] * gy + e[2] < 0) { e[0] = -e[0]; e[1] = -e[1]; e[2] = -e[2]; }
}

/* Whether pixel (x, y)'s square meets triangle t. */
static int touches(int t, int x, int y) {
    float s[3][2];
    screen(t, s);
    float cx = x + 0.5f, cy = y + 0.5f;
    float mx = fminf(s[0][0], fminf(s[1][0], s[2][0])), Mx = fmaxf(s[0][0], fmaxf(s[1][0], s[2][0]));
    float my = fminf(s[0][1], fminf(s[1][1], s[2][1])), My = fmaxf(s[0][1], fmaxf(s[1][1], s[2][1]));
    if (cx + 0.5f < mx || cx - 0.5f > Mx || cy + 0.5f < my || cy - 0.5f > My) return 0;
    for (int i = 0; i < 3; i++) {
        float e[3];
        edge(s, i, e);
        if (e[0] * cx + e[1] * cy + e[2] + 0.5f * (fabsf(e[0]) + fabsf(e[1])) < 0) return 0;
    }
    return 1;
}

/* Direct3D's standard 4, 8 and 16 sample positions, in sixteenths of a pixel. */
static const int standard4[4][2] = {{-2, -6}, {6, -2}, {-6, 2}, {2, 6}};
static const int standard8[8][2] = {{1, -3}, {-1, 3}, {5, 1}, {-3, -5}, {-5, 5}, {-7, -1}, {3, 7}, {7, -7}};

static const int standard16[16][2] = {{1, 1}, {-1, -3}, {-3, 2}, {4, -1}, {-5, -2}, {2, 5}, {5, 3}, {3, -5},
                                      {-2, 6}, {0, -7}, {-4, -6}, {-6, 4}, {-8, 0}, {7, -4}, {6, 7}, {-7, -8}};

/* How many of pixel (x, y)'s N standard positions lie inside triangle t. */
static int samples_inside(int t, int x, int y, int n) {
    float s[3][2];
    screen(t, s);
    int count = 0;
    for (int k = 0; k < n; k++) {
        const int *p = n == 4 ? standard4[k] : n == 8 ? standard8[k] : standard16[k];
        float px = x + 0.5f + p[0] / 16.0f, py = y + 0.5f + p[1] / 16.0f;
        int inside = 1;
        for (int i = 0; i < 3; i++) {
            float e[3];
            edge(s, i, e);
            if (e[0] * px + e[1] * py + e[2] < 0) inside = 0;
        }
        count += inside;
    }
    return count;
}
static int expected_count(int x, int y, int n) {
    int first = samples_inside(0, x, y, n);
    return first ? first : samples_inside(1, x, y, n);
}

static ID3D11Device *d;
static ID3D11Device3 *d3;
static ID3D11DeviceContext *ctx;
static ID3D11Texture2D *target, *staging;
static ID3D11RenderTargetView *rtv;

/* Draws both triangles with `ps` and `raster` into the cleared target and reads it back into `out`. */
static int draw(ID3D11PixelShader *ps, ID3D11RasterizerState *raster, float *out) {
    const float clear[4] = {0, 0, 0, 0};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->RSSetState(ctx, raster);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 6, 0);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    for (int y = 0; y < SIDE; y++) memcpy(out + 4 * SIDE * y, (const uint8_t *)mapped.pData + y * mapped.RowPitch, 16 * SIDE);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    return 0;
}

/* A rasterizer state of no culling, with `forced` samples and conservative rasterization `conservative`. */
static HRESULT raster_state(unsigned forced, unsigned conservative, ID3D11RasterizerState2 **out) {
    D3D11_RASTERIZER_DESC2 desc = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE, forced,
                                   (D3D11_CONSERVATIVE_RASTERIZATION_MODE)conservative};
    *out = NULL;
    return d3->lpVtbl->CreateRasterizerState2(d3, &desc, out);
}

/* How many of pixel (x, y)'s 16 positions lie within 1/256 of a pixel of an edge of either triangle, on which side of it a
 * rasterizer that rounds vertices to that grid may put them. */
static int samples_on_edges(int x, int y) {
    int count = 0;
    for (int k = 0; k < 16; k++) {
        int near = 0;
        for (int t = 0; t < 2; t++) {
            float s[3][2];
            screen(t, s);
            for (int i = 0; i < 3; i++) {
                float e[3];
                edge(s, i, e);
                const float at = e[0] * (x + 0.5f + standard16[k][0] / 16.0f) + e[1] * (y + 0.5f + standard16[k][1] / 16.0f) + e[2];
                if (fabsf(at) <= sqrtf(e[0] * e[0] + e[1] * e[1]) / 256) near = 1;
            }
        }
        count += near;
    }
    return count;
}

static float images[3][SIDE * SIDE * 4];

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D11_TARGET");
#if defined(__linux__) || defined(HOST_LINUX)
    const int native = 1;
    (void)where;
#else
    const int native = !where || strcmp(where, "vulkan");    /* Metal; MoltenVK has none */
#endif
    const D3D_FEATURE_LEVEL level = native ? D3D_FEATURE_LEVEL_11_1 : TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D11Device3, (void **)&d3) == S_OK);
    D3D11_FEATURE_DATA_D3D11_OPTIONS options;
    D3D11_FEATURE_DATA_D3D11_OPTIONS2 options2;
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options)) == S_OK);
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS2, &options2, sizeof(options2)) == S_OK);
    EXPECT(!options.UAVOnlyRenderingForcedSampleCount == !native);
    EXPECT(options2.ConservativeRasterizationTier == (native ? CONSERVATIVE_TIER : D3D11_CONSERVATIVE_RASTERIZATION_NOT_SUPPORTED));

    ID3D11RasterizerState2 *plain = NULL, *conservative = NULL, *eight = NULL, *four = NULL, *sixteen = NULL, *refused = NULL;
    EXPECT(raster_state(0, 0, &plain) == S_OK);
    if (!native) {
        EXPECT(raster_state(4, 0, &refused) == E_INVALIDARG && !refused);
        EXPECT(raster_state(0, 1, &refused) == E_INVALIDARG && !refused);
        plain->lpVtbl->Release(plain);
        d3->lpVtbl->Release(d3);
        ctx->lpVtbl->Release(ctx);
        EXPECT(d->lpVtbl->Release(d) == 0);
        printf("forced: none on host Vulkan\n");
        return 0;
    }
    EXPECT(raster_state(3, 0, &refused) == E_INVALIDARG && !refused);
    {
        /* 16 is 11_1's. */
        const D3D_FEATURE_LEVEL lower = D3D_FEATURE_LEVEL_11_0;
        ID3D11Device *below = NULL;
        ID3D11Device3 *kept = d3;
        EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &lower, 1, D3D11_SDK_VERSION, &below, NULL, NULL) == S_OK);
        EXPECT(below->lpVtbl->QueryInterface(below, &IID_ID3D11Device3, (void **)&d3) == S_OK);
        EXPECT(raster_state(16, 0, &refused) == E_INVALIDARG && !refused);
        d3->lpVtbl->Release(d3);
        EXPECT(below->lpVtbl->Release(below) == 0);
        d3 = kept;
    }
    EXPECT(raster_state(16, 0, &sixteen) == S_OK);
    EXPECT(raster_state(0, 1, &conservative) == S_OK);
    EXPECT(raster_state(8, 0, &eight) == S_OK);
    EXPECT(raster_state(4, 0, &four) == S_OK);
    D3D11_RASTERIZER_DESC2 back;
    memset(&back, 0xcc, sizeof(back));
    conservative->lpVtbl->GetDesc2(conservative, &back);
    EXPECT(back.ConservativeRaster == D3D11_CONSERVATIVE_RASTERIZATION_MODE_ON && back.ForcedSampleCount == 0);
    D3D11_RASTERIZER_DESC1 back1;
    memset(&back1, 0xcc, sizeof(back1));
    eight->lpVtbl->GetDesc1(eight, &back1);
    EXPECT(back1.ForcedSampleCount == 8 && back1.CullMode == D3D11_CULL_NONE);

    size_t vs_size = 0, attr_size = 0, count_size = 0, uav_size = 0;
    void *vs_code = load("vs_main", &vs_size), *attr_code = load("ps_attr", &attr_size), *count_code = load("ps_count", &count_size),
         *uav_code = load("ps_uav", &uav_size);
    EXPECT(vs_code && attr_code && count_code && uav_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps_attr = NULL, *ps_count = NULL, *ps_uav = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, attr_code, attr_size, NULL, &ps_attr) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, count_code, count_size, NULL, &ps_count) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, uav_code, uav_size, NULL, &ps_uav) == S_OK);
    const D3D11_INPUT_ELEMENT_DESC elements[2] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"ATTR", 0, DXGI_FORMAT_R32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, elements, 2, vs_code, vs_size, &layout) == S_OK);
    D3D11_BUFFER_DESC bd = {sizeof(triangles), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA bdata = {triangles, 0, 0};
    ID3D11Buffer *vb = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &bdata, &vb) == S_OK);
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);

    UINT stride = 20, offset = 0;
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &stride, &offset);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    EXPECT(!draw(ps_attr, (ID3D11RasterizerState *)plain, images[0]));
    EXPECT(!draw(ps_attr, (ID3D11RasterizerState *)conservative, images[1]));
    EXPECT(!draw(ps_count, (ID3D11RasterizerState *)eight, images[2]));

    /* UAV-only rendering at 4 samples, then 16: the count at each pixel, 0 elsewhere. */
    D3D11_TEXTURE2D_DESC ud = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R32_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    ID3D11Texture2D *counts = NULL, *counts_staging = NULL;
    ID3D11UnorderedAccessView *uav = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &ud, NULL, &counts) == S_OK);
    EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)counts, NULL, &uav) == S_OK);
    ud.Usage = D3D11_USAGE_STAGING;
    ud.BindFlags = 0;
    ud.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &ud, NULL, &counts_staging) == S_OK);
    const UINT zeros[4] = {0, 0, 0, 0};
    int fours = 0, stored = 0, sixteens = 0;
    for (int round = 0; round < 2; round++) {
        const int n = round ? 16 : 4;
        ctx->lpVtbl->ClearUnorderedAccessViewUint(ctx, uav, zeros);
        ctx->lpVtbl->OMSetRenderTargetsAndUnorderedAccessViews(ctx, 0, NULL, NULL, 0, 1, &uav, NULL);
        ctx->lpVtbl->RSSetState(ctx, (ID3D11RasterizerState *)(round ? sixteen : four));
        ctx->lpVtbl->PSSetShader(ctx, ps_uav, NULL, 0);
        ctx->lpVtbl->Draw(ctx, 6, 0);
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)counts_staging, (ID3D11Resource *)counts);
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)counts_staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        for (int y = 0; y < SIDE; y++)
            for (int x = 0; x < SIDE; x++) {
                const int got = (int)((const uint32_t *)((const uint8_t *)mapped.pData + y * mapped.RowPitch))[x];
                const int want = expected_count(x, y, n);
                if (!round) stored += got != 0;
                if (got == want || (round && abs(got - want) <= samples_on_edges(x, y))) continue;
                if (round) sixteens++;
                else fours++;
                fprintf(stderr, "%dx UAV pixel (%d, %d): %d samples, expected %d\n", n, x, y, got, want);
            }
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)counts_staging, 0);
    }

    int plain_count = 0, grown = 0, extra = 0, missing = 0, attributes = 0, eights = 0;
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            const float *a = images[0] + 4 * (y * SIDE + x), *b = images[1] + 4 * (y * SIDE + x), *c = images[2] + 4 * (y * SIDE + x);
            int want = touches(0, x, y) || touches(1, x, y);
            int got = b[1] > 0;
            plain_count += a[1] > 0;
            grown += got;
            if (got && !want) extra++;
            if (want && !got) missing++;
            if (a[1] > 0 && got && fabsf(a[0] - b[0]) > 1e-3f) attributes++;
            int eight_want = expected_count(x, y, 8);
            if ((c[1] > 0 ? (int)c[0] : 0) != eight_want && eights++ < 4)
                fprintf(stderr, "8x pixel (%d, %d): %g samples, expected %d\n", x, y, c[1] > 0 ? c[0] : 0, eight_want);
        }
    printf("forced: plain %d conservative %d (extra %d, missing %d, attribute mismatches %d); 8x target count mismatches %d; "
           "4x UAV-only %d pixels, count mismatches %d, at 16 %d\n", plain_count, grown, extra, missing, attributes, eights, stored, fours, sixteens);
    EXPECT(extra == 0 && missing == 0 && attributes == 0 && grown > plain_count && eights == 0 && fours == 0 && sixteens == 0 && stored > 0);

    ctx->lpVtbl->ClearState(ctx);
    uav->lpVtbl->Release(uav);
    counts->lpVtbl->Release(counts);
    counts_staging->lpVtbl->Release(counts_staging);
    layout->lpVtbl->Release(layout);
    vb->lpVtbl->Release(vb);
    rtv->lpVtbl->Release(rtv);
    target->lpVtbl->Release(target);
    staging->lpVtbl->Release(staging);
    vs->lpVtbl->Release(vs);
    ps_attr->lpVtbl->Release(ps_attr);
    ps_count->lpVtbl->Release(ps_count);
    ps_uav->lpVtbl->Release(ps_uav);
    plain->lpVtbl->Release(plain);
    conservative->lpVtbl->Release(conservative);
    eight->lpVtbl->Release(eight);
    four->lpVtbl->Release(four);
    sixteen->lpVtbl->Release(sixteen);
    free(vs_code);
    free(attr_code);
    free(count_code);
    free(uav_code);
    d3->lpVtbl->Release(d3);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("forced: ok\n");
    return 0;
}
