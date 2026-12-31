/* Samplers' LOD bias: Metal's lodBias does nothing on Apple 8 GPUs, so Tezhip's Metal
 * stages add the bias a sampler binding carries; host Vulkan's samplers apply it. An 8 x 8 texture of four levels,
 * each level's red its level times 64 (bias.hlsl), is sampled with point filtering over an 8 x 8 target, so implicit
 * and gradient samples sit at LOD 0. For sampler biases 0, 1, 2 and -1, the level read must be:
 * - Sample: the bias (clamped to the levels);
 * - SampleBias(1): 1 plus the bias;
 * - SampleLevel(1): 1 plus the bias (Direct3D applies the sampler's bias to explicit levels too);
 * - SampleGrad with one texel's gradients: the bias.
 * Two samplers in one shader (s0 bias 0, s1 bias 2) each add their own. A sampler's description reports its bias. */
#include <tezhip/d3d11.h>
#include <float.h>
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
    snprintf(path, sizeof(path), "%s/bias.%s.dxbc", directory, name);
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
static ID3D11Texture2D *target, *staging;
static ID3D11RenderTargetView *rtv;

static ID3D11SamplerState *sampler(float bias) {
    D3D11_SAMPLER_DESC desc;
    memset(&desc, 0, sizeof(desc));
    desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.MipLODBias = bias;
    desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    desc.MaxLOD = FLT_MAX;
    ID3D11SamplerState *s = NULL;
    if (d->lpVtbl->CreateSamplerState(d, &desc, &s) != S_OK) return NULL;
    D3D11_SAMPLER_DESC got;
    s->lpVtbl->GetDesc(s, &got);
    if (got.MipLODBias != bias) { s->lpVtbl->Release(s); return NULL; }
    return s;
}

/* Draws with `ps` and answers the target's first texel. */
static unsigned draw(ID3D11PixelShader *ps) {
    const float clear[4] = {0, 0, 1, 1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) != S_OK) return 0xdeadbeef;
    unsigned texel = *(const unsigned *)mapped.pData;
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    return texel;
}

/* The level a texel's channel (0 red, 1 green) reads, or -1. */
static int level_of(unsigned texel, int channel) {
    unsigned value = (texel >> (8 * channel)) & 0xff;
    for (int level = 0; level < 4; ++level) {
        int expected = level * 64;
        if ((int)value >= expected - 1 && (int)value <= expected + 1) return level;
    }
    return -1;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);

    /* The sampled texture: level L's texels are (64 L, 0, 0, 255). */
    unsigned levels[4][64];
    D3D11_SUBRESOURCE_DATA data[4];
    for (int l = 0; l < 4; ++l) {
        for (int i = 0; i < 64; ++i) levels[l][i] = 0xff000000u | (unsigned)(64 * l);
        data[l].pSysMem = levels[l];
        data[l].SysMemPitch = (8u >> l) * 4;
        data[l].SysMemSlicePitch = 0;
    }
    D3D11_TEXTURE2D_DESC td = {8, 8, 4, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Texture2D *texture = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, data, &texture) == S_OK);
    ID3D11ShaderResourceView *view = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)texture, NULL, &view) == S_OK);

    D3D11_TEXTURE2D_DESC rd = {8, 8, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &rd, NULL, &target) == S_OK);
    rd.Usage = D3D11_USAGE_STAGING;
    rd.BindFlags = 0;
    rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &rd, NULL, &staging) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);

    size_t size = 0;
    void *code = load(directory, "vs_main", &size);
    EXPECT(code);
    ID3D11VertexShader *vs = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, code, size, NULL, &vs) == S_OK);
    free(code);
    static const char *const names[5] = {"ps_sample", "ps_bias", "ps_level", "ps_grad", "ps_two"};
    ID3D11PixelShader *ps[5];
    for (int k = 0; k < 5; ++k) {
        code = load(directory, names[k], &size);
        EXPECT(code);
        EXPECT(d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps[k]) == S_OK);
        free(code);
    }

    D3D11_VIEWPORT viewport = {0, 0, 8, 8, 0, 1};
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &view);

    /* Each shader under each bias: the level expected, before clamping to [0, 3]. */
    static const float biases[4] = {0.0f, 1.0f, 2.0f, -1.0f};
    static const int base[4] = {0, 1, 1, 0}; /* Sample, SampleBias(1), SampleLevel(1), SampleGrad */
    for (int b = 0; b < 4; ++b) {
        ID3D11SamplerState *s = sampler(biases[b]);
        EXPECT(s);
        ctx->lpVtbl->PSSetSamplers(ctx, 0, 1, &s);
        for (int k = 0; k < 4; ++k) {
            int expected = base[k] + (int)biases[b];
            if (expected < 0) expected = 0;
            if (expected > 3) expected = 3;
            unsigned texel = draw(ps[k]);
            if (level_of(texel, 0) != expected) {
                fprintf(stderr, "%s with bias %g: texel 0x%08x, expected level %d\n", names[k], biases[b], texel, expected);
                return 1;
            }
        }
        s->lpVtbl->Release(s);
    }

    /* Two samplers, each with its bias. */
    ID3D11SamplerState *pair[2] = {sampler(0.0f), sampler(2.0f)};
    EXPECT(pair[0] && pair[1]);
    ctx->lpVtbl->PSSetSamplers(ctx, 0, 2, pair);
    unsigned texel = draw(ps[4]);
    EXPECT(level_of(texel, 0) == 0 && level_of(texel, 1) == 2);
    /* Swapped: the bindings follow their samplers. */
    ID3D11SamplerState *swapped[2] = {pair[1], pair[0]};
    ctx->lpVtbl->PSSetSamplers(ctx, 0, 2, swapped);
    texel = draw(ps[4]);
    EXPECT(level_of(texel, 0) == 2 && level_of(texel, 1) == 0);
    pair[0]->lpVtbl->Release(pair[0]);
    pair[1]->lpVtbl->Release(pair[1]);

    ctx->lpVtbl->ClearState(ctx);
    for (int k = 0; k < 5; ++k) ps[k]->lpVtbl->Release(ps[k]);
    vs->lpVtbl->Release(vs);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    view->lpVtbl->Release(view);
    texture->lpVtbl->Release(texture);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("bias: ok\n");
    return 0;
}
