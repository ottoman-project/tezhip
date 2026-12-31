/* RESOURCE_CLAMP textures' minimum LOD, on Metal: an 8 x 8 texture of
 * four levels, level L's texels red L * 64, sampled with point filtering over an 8 x 8 target (implicit and gradient
 * samples at LOD 0). With SetResourceMinLOD(2):
 * - Sample, and SampleGrad with one texel's gradients, read level 2;
 * - SampleLevel(1) reads level 2 and SampleLevel(3) level 3;
 * - a vertex stage's SampleLevel(0) reads level 2;
 * - GetResourceMinLOD answers 2; a texture without RESOURCE_CLAMP ignores the call (reads level 0, answers 0);
 * - SetResourceMinLOD(0) brings level 0 back with every binding as it was.
 * On host Vulkan the textures are made and sampled, the minimum LOD answered, and not applied (MoltenVK). */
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
#define SIDE 8
#define RESOURCE_CLAMP 0x80u

static const char *directory = "tests/d3d11";
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
static ID3D11Texture2D *target, *staging;
static ID3D11RenderTargetView *rtv;
static ID3D11Buffer *cb;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/clamp.%s.dxbc", directory, name);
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

static ID3D11PixelShader *pixel(const char *name) {
    size_t n = 0;
    void *code = load(name, &n);
    ID3D11PixelShader *ps = NULL;
    if (code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps) != S_OK) ps = NULL;
    free(code);
    return ps;
}

/* Draws with `vs` and `ps` at level `level` and answers the level the first texel's red names, or -1. */
static int draw(ID3D11VertexShader *vs, ID3D11PixelShader *ps, float level) {
    const float constants[4] = {level, 0, 0, 0};
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)cb, 0, NULL, constants, 0, 0);
    const float clear[4] = {0, 0, 1, 1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) != S_OK) return -2;
    unsigned texel = *(const unsigned *)mapped.pData;
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    unsigned red = texel & 0xff;
    for (int l = 0; l < 4; ++l) if ((int)red >= l * 64 - 1 && (int)red <= l * 64 + 1) return l;
    return -1;
}

static ID3D11Texture2D *levels(unsigned misc) {
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 4, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, misc};
    unsigned texels[4][SIDE * SIDE];
    D3D11_SUBRESOURCE_DATA data[4];
    for (int l = 0; l < 4; ++l) {
        for (int k = 0; k < SIDE * SIDE; ++k) texels[l][k] = 0xff000000u | (unsigned)(l * 64);
        data[l].pSysMem = texels[l];
        data[l].SysMemPitch = (UINT)((SIDE >> l) * 4);
        data[l].SysMemSlicePitch = 0;
    }
    ID3D11Texture2D *t = NULL;
    return d->lpVtbl->CreateTexture2D(d, &td, data, &t) == S_OK ? t : NULL;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D11_TARGET");
    const int metal = !where || strcmp(where, "vulkan");
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t n = 0;
    void *code = load("vs_main", &n);
    ID3D11VertexShader *vs = NULL, *vs_read = NULL;
    EXPECT(code && d->lpVtbl->CreateVertexShader(d, code, n, NULL, &vs) == S_OK);
    free(code);
    code = load("vs_read", &n);
    EXPECT(code && d->lpVtbl->CreateVertexShader(d, code, n, NULL, &vs_read) == S_OK);
    free(code);
    ID3D11PixelShader *ps_sample = pixel("ps_sample"), *ps_level = pixel("ps_level"), *ps_grad = pixel("ps_grad"), *ps_plain = pixel("ps_plain"),
        *ps_color = pixel("ps_color");
    EXPECT(ps_sample && ps_level && ps_grad && ps_plain && ps_color);
    D3D11_BUFFER_DESC bd = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &cb) == S_OK);
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);

    ID3D11Texture2D *clamped = levels(RESOURCE_CLAMP), *plain = levels(0);
    EXPECT(clamped && plain);
    ID3D11ShaderResourceView *views[2] = {NULL, NULL};
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)clamped, NULL, &views[0]) == S_OK);
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)plain, NULL, &views[1]) == S_OK);
    D3D11_SAMPLER_DESC sd;
    memset(&sd, 0, sizeof(sd));
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = FLT_MAX;
    ID3D11SamplerState *sampler = NULL;
    EXPECT(d->lpVtbl->CreateSamplerState(d, &sd, &sampler) == S_OK);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 2, views);
    ctx->lpVtbl->VSSetShaderResources(ctx, 0, 2, views);
    ctx->lpVtbl->PSSetSamplers(ctx, 0, 1, &sampler);
    ctx->lpVtbl->VSSetSamplers(ctx, 0, 1, &sampler);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &cb);

    /* No minimum LOD yet. */
    EXPECT(draw(vs, ps_sample, 0) == 0);
    EXPECT(draw(vs, ps_level, 1) == 1);
    ctx->lpVtbl->SetResourceMinLOD(ctx, (ID3D11Resource *)clamped, 2.0f);
    ctx->lpVtbl->SetResourceMinLOD(ctx, (ID3D11Resource *)plain, 2.0f);
    EXPECT(ctx->lpVtbl->GetResourceMinLOD(ctx, (ID3D11Resource *)clamped) == 2.0f);
    EXPECT(ctx->lpVtbl->GetResourceMinLOD(ctx, (ID3D11Resource *)plain) == 0.0f);
    EXPECT(draw(vs, ps_plain, 0) == 0);
    if (metal) {
        int got;
        if ((got = draw(vs, ps_sample, 0)) != 2) { fprintf(stderr, "Sample: level %d, expected 2\n", got); return 1; }
        if ((got = draw(vs, ps_grad, 0)) != 2) { fprintf(stderr, "SampleGrad: level %d, expected 2\n", got); return 1; }
        if ((got = draw(vs, ps_level, 1)) != 2) { fprintf(stderr, "SampleLevel(1): level %d, expected 2\n", got); return 1; }
        if ((got = draw(vs, ps_level, 3)) != 3) { fprintf(stderr, "SampleLevel(3): level %d, expected 3\n", got); return 1; }
        if ((got = draw(vs_read, ps_color, 0)) != 2) { fprintf(stderr, "vertex SampleLevel(0): level %d, expected 2\n", got); return 1; }
    }
    ctx->lpVtbl->SetResourceMinLOD(ctx, (ID3D11Resource *)clamped, 0.0f);
    EXPECT(draw(vs, ps_sample, 0) == 0);
    EXPECT(draw(vs_read, ps_color, 0) == 0);

    ctx->lpVtbl->ClearState(ctx);
    sampler->lpVtbl->Release(sampler);
    views[0]->lpVtbl->Release(views[0]);
    views[1]->lpVtbl->Release(views[1]);
    clamped->lpVtbl->Release(clamped);
    plain->lpVtbl->Release(plain);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    cb->lpVtbl->Release(cb);
    ps_sample->lpVtbl->Release(ps_sample);
    ps_level->lpVtbl->Release(ps_level);
    ps_grad->lpVtbl->Release(ps_grad);
    ps_plain->lpVtbl->Release(ps_plain);
    ps_color->lpVtbl->Release(ps_color);
    vs_read->lpVtbl->Release(vs_read);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("clamp: ok\n");
    return 0;
}
