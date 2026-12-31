/* A pixel shader's memory writes once a pixel on multisampled targets: Metal runs any fragment
 * function writing memory once a sample, where D3D11 shades once a pixel unless the shader reads SV_SampleIndex or
 * interpolates at samples (Wine's test_sample_shading, X2).
 * - A pixel shader counting its invocations with an atomic over a 32x32 quad: 1024 at 1 sample, and at 4 from 1024 to
 *   1056 (the diagonal's pixels shaded once by each triangle, as Wine's test allows); one reading SV_SampleIndex: 1024
 *   at 1 sample, 4096 at 4.
 * - Host Vulkan (MoltenVK, on the same GPU) keeps Metal's count, reported and not expected.
 * Argument: the directory holding the pixel_effects.*.dxbc shaders (tests/d3d11/pixel_effects.sh). */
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
    snprintf(path, sizeof(path), "%s/pixel_effects.%s.dxbc", directory, name);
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

/* The invocations of `ps` over a 32x32 target of `samples`, counted through `uav` into `counter`; ~0u on failure. */
static unsigned count(ID3D11PixelShader *ps, UINT samples, ID3D11Buffer *counter, ID3D11UnorderedAccessView *uav, ID3D11Buffer *staging) {
    D3D11_TEXTURE2D_DESC desc = {.Width = 32, .Height = 32, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {samples, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *target = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    if (d->lpVtbl->CreateTexture2D(d, &desc, NULL, &target) != S_OK) return ~0u;
    if (d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) != S_OK) return ~0u;
    static const UINT zero[4] = {0, 0, 0, 0};
    ctx->lpVtbl->ClearUnorderedAccessViewUint(ctx, uav, zero);
    ctx->lpVtbl->OMSetRenderTargetsAndUnorderedAccessViews(ctx, 1, &rtv, NULL, 1, 1, &uav, NULL);
    D3D11_VIEWPORT vp = {0, 0, 32, 32, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &vp);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 4, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 0, NULL, NULL);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)counter);
    D3D11_MAPPED_SUBRESOURCE m;
    unsigned value = ~0u;
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m) == S_OK) {
        memcpy(&value, m.pData, 4);
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    }
    rtv->lpVtbl->Release(rtv);
    target->lpVtbl->Release(target);
    return value;
}

int main(int argc, char **argv) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(argc > 1);
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    const char *target = getenv("TEZHIP_D3D11_TARGET");
    int metal = !target || !strcmp(target, "metal");
    static const char *const names[] = {"vs_full", "ps_count", "ps_count_sample"};
    void *codes[3];
    size_t sizes[3];
    for (int k = 0; k < 3; k++) {
        codes[k] = load(argv[1], names[k], &sizes[k]);
        EXPECT(codes[k]);
    }
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *pixel = NULL, *sampled = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, codes[0], sizes[0], NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[1], sizes[1], NULL, &pixel) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, codes[2], sizes[2], NULL, &sampled) == S_OK);
    D3D11_BUFFER_DESC bd = {.ByteWidth = 16, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_UNORDERED_ACCESS};
    ID3D11Buffer *counter = NULL, *staging = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &counter) == S_OK);
    D3D11_BUFFER_DESC sd = {.ByteWidth = 16, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    EXPECT(d->lpVtbl->CreateBuffer(d, &sd, NULL, &staging) == S_OK);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = DXGI_FORMAT_R32_UINT, .ViewDimension = D3D11_UAV_DIMENSION_BUFFER};
    ud.Buffer.NumElements = 4;
    ID3D11UnorderedAccessView *uav = NULL;
    EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)counter, &ud, &uav) == S_OK);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);

    unsigned pixel1 = count(pixel, 1, counter, uav, staging), pixel4 = count(pixel, 4, counter, uav, staging);
    unsigned sampled1 = count(sampled, 1, counter, uav, staging), sampled4 = count(sampled, 4, counter, uav, staging);
    printf("pixel_effects: once a pixel %u at 1x, %u at 4x; once a sample %u at 1x, %u at 4x\n", pixel1, pixel4, sampled1, sampled4);
    EXPECT(pixel1 == 1024 && sampled1 == 1024 && sampled4 == 4096);
    if (metal) EXPECT(pixel4 >= 1024 && pixel4 <= 1056);
    else EXPECT((pixel4 >= 1024 && pixel4 <= 1056) || pixel4 == 4096);

    uav->lpVtbl->Release(uav);
    staging->lpVtbl->Release(staging);
    counter->lpVtbl->Release(counter);
    sampled->lpVtbl->Release(sampled);
    pixel->lpVtbl->Release(pixel);
    vs->lpVtbl->Release(vs);
    for (int k = 0; k < 3; k++) free(codes[k]);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("pixel_effects: ok\n");
    return 0;
}
