/* Geometry streams rasterized (streams.hlsl). Two points, each giving stream 0 one record and
 * stream 1 two, with a declaration capturing stream 0 to slot 0 and stream 1 to slot 1, drawn to a 3x1 target:
 * - rasterizing stream 0 draws its last point in pixel 0 alone, stream 1 its last in pixel 2 alone, and none nothing;
 * - each slot holds its stream's records whichever is rasterized;
 * - a stream without a target bound still rasterizes;
 * - statistics of both streams, begun before the first draw and ended after the last, count each stream's own primitives while
 *   the rasterized stream changes between draws, and a second pair around one draw counts its alone.
 * MoltenVK has no stream output (E_NOTIMPL at creation).
 * Argument: the directory holding the streams.*.dxbc shaders (tests/d3d11/streams.sh). */
#if defined(__linux__) || defined(HOST_LINUX)
#define METAL_DEFAULT 0
#else
#define METAL_DEFAULT 1
#endif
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

static const char *directory;
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/streams.%s.dxbc", directory, name);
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

/* The first `bytes` of a buffer or of a 3x1 RGBA32F texture. */
static int read_back(ID3D11Resource *from, int buffer, void *into, size_t bytes) {
    ID3D11Resource *staging = NULL;
    if (buffer) {
        D3D11_BUFFER_DESC bd = {.ByteWidth = 256, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
        EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, (ID3D11Buffer **)&staging) == S_OK);
    } else {
        D3D11_TEXTURE2D_DESC td = {.Width = 3, .Height = 1, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                   .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, (ID3D11Texture2D **)&staging) == S_OK);
    }
    ctx->lpVtbl->CopyResource(ctx, staging, from);
    D3D11_MAPPED_SUBRESOURCE map;
    EXPECT(ctx->lpVtbl->Map(ctx, staging, 0, D3D11_MAP_READ, 0, &map) == S_OK);
    memcpy(into, map.pData, bytes);
    ctx->lpVtbl->Unmap(ctx, staging, 0);
    staging->lpVtbl->Release(staging);
    return 0;
}

static int check(const float *got, const float *want, int count, const char *what, int step) {
    if (!memcmp(got, want, (size_t)count * sizeof(float))) return 1;
    for (int i = 0; i < count; i++)
        if (got[i] != want[i]) fprintf(stderr, "step %d, %s: float %d is %g, expected %g\n", step, what, i, got[i], want[i]);
    return 0;
}

static int counts(ID3D11Query *query, UINT64 want, const char *what) {
    D3D11_QUERY_DATA_SO_STATISTICS data = {0};
    while (ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)query, &data, sizeof(data), 0) == S_FALSE) {}
    if (data.NumPrimitivesWritten == want && data.PrimitivesStorageNeeded == want) return 1;
    fprintf(stderr, "%s: %llu written, %llu needed, expected %llu\n", what, (unsigned long long)data.NumPrimitivesWritten,
            (unsigned long long)data.PrimitivesStorageNeeded, (unsigned long long)want);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    directory = argv[1];
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    const int metal = route ? strcmp(route, "vulkan") != 0 : METAL_DEFAULT;
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t vs_size, gs_size, near_size, far_size;
    void *vs_code = load("vs_main", &vs_size), *gs_code = load("gs_main", &gs_size);
    void *near_code = load("ps_near", &near_size), *far_code = load("ps_far", &far_size);
    EXPECT(vs_code && gs_code && near_code && far_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps[2] = {NULL, NULL};
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, near_code, near_size, NULL, &ps[0]) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, far_code, far_size, NULL, &ps[1]) == S_OK);
    const D3D11_SO_DECLARATION_ENTRY declaration[2] = {{0, "VALUE", 0, 0, 4, 0}, {1, "OTHER", 0, 0, 4, 1}};
    const UINT strides[2] = {16, 16};
    const UINT rasterized[3] = {0, 1, D3D11_SO_NO_RASTERIZED_STREAM};
    ID3D11GeometryShader *gs[3] = {NULL, NULL, NULL};
    for (int k = 0; k < 3; k++) {
        HRESULT hr = d->lpVtbl->CreateGeometryShaderWithStreamOutput(d, gs_code, gs_size, declaration, 2, strides, 2, rasterized[k], NULL, &gs[k]);
        if (!metal && METAL_DEFAULT) {
            EXPECT(hr == E_NOTIMPL && !gs[k]);
            printf("streams: none on MoltenVK\n");
            return 0;
        }
        EXPECT(hr == S_OK);
    }
    D3D11_BUFFER_DESC bd = {.ByteWidth = 256, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_STREAM_OUTPUT};
    ID3D11Buffer *so[2] = {NULL, NULL}, *unbound[2] = {NULL, NULL};
    for (int k = 0; k < 2; k++) EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &so[k]) == S_OK);
    D3D11_TEXTURE2D_DESC td = {.Width = 3, .Height = 1, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                               .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *texture = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &texture) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)texture, NULL, &rtv) == S_OK);
    const D3D11_VIEWPORT vp = {0, 0, 3, 1, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &vp);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);

    ID3D11Query *whole[2] = {NULL, NULL}, *one[2] = {NULL, NULL};
    for (int k = 0; k < 2; k++) {
        D3D11_QUERY_DESC qd = {.Query = k ? D3D11_QUERY_SO_STATISTICS_STREAM1 : D3D11_QUERY_SO_STATISTICS_STREAM0};
        EXPECT(d->lpVtbl->CreateQuery(d, &qd, &whole[k]) == S_OK && d->lpVtbl->CreateQuery(d, &qd, &one[k]) == S_OK);
        ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)whole[k]);
    }

    static const float stream0[8] = {1, 0, 0, 1, 1, 0, 1, 1};
    static const float stream1[16] = {0, 1, 0, 1, 0, 1, 0.5f, 1, 0, 1, 1, 1, 0, 1, 1.5f, 1};
    /* The shaders drawn, in order; the last three with no target, or slot 0's alone, bound. */
    static const int order[] = {0, 1, 0, 2, 1, 1, 0, 1};
    const int steps = (int)(sizeof(order) / sizeof(order[0])), bound = steps - 3;
    int ok = 1;
    for (int k = 0; k < steps; k++) {
        static const float clear[4] = {0.25f, 0.25f, 0.25f, 0.25f};
        static const UINT zeros[2] = {0, 0};
        ID3D11Buffer *first[2] = {so[0], NULL};
        ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
        ctx->lpVtbl->SOSetTargets(ctx, 2, k < bound ? so : k == steps - 1 ? first : unbound, zeros);
        ctx->lpVtbl->GSSetShader(ctx, gs[order[k]], NULL, 0);
        ctx->lpVtbl->PSSetShader(ctx, ps[order[k] == 1], NULL, 0);
        if (k == 1) for (int q = 0; q < 2; q++) ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)one[q]);
        ctx->lpVtbl->Draw(ctx, 2, 0);
        if (k == 1) for (int q = 0; q < 2; q++) ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)one[q]);
        if (k == bound - 1) for (int q = 0; q < 2; q++) ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)whole[q]);
        float pixels[12], want[12], records[16];
        for (int i = 0; i < 12; i++) want[i] = 0.25f;
        if (order[k] == 0) memcpy(want, stream0 + 4, 16);
        if (order[k] == 1) memcpy(want + 8, stream1 + 12, 16);
        if (read_back((ID3D11Resource *)texture, 0, pixels, sizeof(pixels))) return 1;
        ok &= check(pixels, want, 12, "pixels", k);
        if (k >= bound && k != steps - 1) continue;
        ctx->lpVtbl->SOSetTargets(ctx, 2, unbound, zeros);
        if (read_back((ID3D11Resource *)so[0], 1, records, sizeof(stream0))) return 1;
        ok &= check(records, stream0, 8, "slot 0", k);
        if (k >= bound) continue;
        if (read_back((ID3D11Resource *)so[1], 1, records, sizeof(stream1))) return 1;
        ok &= check(records, stream1, 16, "slot 1", k);
    }
    ok &= counts(whole[0], (UINT64)bound * 2, "stream 0") & counts(whole[1], (UINT64)bound * 4, "stream 1");
    ok &= counts(one[0], 2, "stream 0, one draw") & counts(one[1], 4, "stream 1, one draw");
    EXPECT(ok);
    for (int k = 0; k < 2; k++) {
        whole[k]->lpVtbl->Release(whole[k]);
        one[k]->lpVtbl->Release(one[k]);
        so[k]->lpVtbl->Release(so[k]);
        ps[k]->lpVtbl->Release(ps[k]);
    }
    for (int k = 0; k < 3; k++) gs[k]->lpVtbl->Release(gs[k]);
    rtv->lpVtbl->Release(rtv);
    texture->lpVtbl->Release(texture);
    vs->lpVtbl->Release(vs);
    free(vs_code); free(gs_code); free(near_code); free(far_code);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("streams: ok\n");
    return 0;
}
