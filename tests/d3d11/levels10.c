/* Feature levels 11_0, 10_0 and 10_1: made for real on Metal, where Tezhip has
 * geometry stages and stream output; on Linux's drivers too; none on MoltenVK, which stays at 9_3.
 * - D3D11CreateDevice's default list makes 11_0 on Metal and Linux's drivers (9_3 on MoltenVK); lists of 11_0, 10_0 or 10_1 make them;
 * - at 11_0, hull and compute shaders are taken;
 * - at both, D3D10_X_HARDWARE_OPTIONS answers no compute shaders, and hull and compute shaders are refused;
 * - 10_0 refuses Shader Model 4.1 and cube arrays, which 10_1 takes;
 * - at 10_1, a 4.1 pixel stage's Gather of a 2 x 2 R32_FLOAT texture (1 2 / 3 4) at its centre reads (3, 4, 2, 1).
 * Arguments: the directory of levels10.*.dxbc, tess_clip.hs_main.dxbc and compute.cs_write.dxbc. */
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

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *data = malloc(*size);
    if (data && fread(data, 1, *size, f) != *size) { free(data); data = NULL; }
    fclose(f);
    return data;
}

static ID3D11Device *device_at(D3D_FEATURE_LEVEL want, D3D_FEATURE_LEVEL *got, HRESULT *hr) {
    ID3D11Device *d = NULL;
    *hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &want, 1, D3D11_SDK_VERSION, &d, got, NULL);
    return d;
}

static ID3D11Texture2D *cube_array(ID3D11Device *d, HRESULT *hr) {
    D3D11_TEXTURE2D_DESC td = {.Width = 4, .Height = 4, .MipLevels = 1, .ArraySize = 12, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                               .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE,
                               .MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE};
    ID3D11Texture2D *t = NULL;
    *hr = d->lpVtbl->CreateTexture2D(d, &td, NULL, &t);
    return t;
}

int main(int argc, char **argv) {
    directory = argc > 1 ? argv[1] : "tests/d3d11";
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    const int metal = !route || strcmp(route, "vulkan") != 0;
#if defined(__linux__) || defined(HOST_LINUX)
    const int ten = 1;    /* drivers with geometry stages, stream output and null descriptors */
#else
    const int ten = metal;
#endif
    (void)metal;
    size_t vs_size = 0, gather_size = 0, plain_size = 0, hs_size = 0, cs_size = 0;
    void *vs = load("levels10.vs_main", &vs_size), *gather = load("levels10.ps_gather", &gather_size),
         *plain = load("levels10.ps_plain", &plain_size), *hs = load("tess_clip.hs_main", &hs_size), *cs = load("compute.cs_write", &cs_size);
    EXPECT(vs && gather && plain && hs && cs);

    /* The default list. */
    ID3D11Device *d = NULL;
    D3D_FEATURE_LEVEL got = 0;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &d, &got, NULL) == S_OK);
    EXPECT(got == (ten ? D3D_FEATURE_LEVEL_11_0 : D3D_FEATURE_LEVEL_9_3) && d->lpVtbl->GetFeatureLevel(d) == got);
    d->lpVtbl->Release(d);

    HRESULT hr;
    if (!ten) {
        EXPECT(!device_at(D3D_FEATURE_LEVEL_11_0, &got, &hr) && FAILED(hr));
        EXPECT(!device_at(D3D_FEATURE_LEVEL_10_0, &got, &hr) && FAILED(hr));
        EXPECT(!device_at(D3D_FEATURE_LEVEL_10_1, &got, &hr) && FAILED(hr));
        printf("levels10: host Vulkan stays at 9_3\n");
        return 0;
    }
    /* 11_0: hull and compute shaders. */
    d = device_at(D3D_FEATURE_LEVEL_11_0, &got, &hr);
    EXPECT(d && hr == S_OK && got == D3D_FEATURE_LEVEL_11_0 && d->lpVtbl->GetFeatureLevel(d) == D3D_FEATURE_LEVEL_11_0);
    ID3D11HullShader *hull = NULL;
    ID3D11ComputeShader *compute = NULL;
    EXPECT(d->lpVtbl->CreateHullShader(d, hs, hs_size, NULL, &hull) == S_OK && hull);
    EXPECT(d->lpVtbl->CreateComputeShader(d, cs, cs_size, NULL, &compute) == S_OK && compute);
    compute->lpVtbl->Release(compute);
    hull->lpVtbl->Release(hull);
    EXPECT(d->lpVtbl->Release(d) == 0);
    const D3D_FEATURE_LEVEL levels[2] = {D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_10_1};
    for (int k = 0; k < 2; k++) {
        const int ten_one = levels[k] == D3D_FEATURE_LEVEL_10_1;
        d = device_at(levels[k], &got, &hr);
        EXPECT(hr == S_OK && d && got == levels[k] && d->lpVtbl->GetFeatureLevel(d) == levels[k]);
        D3D11_FEATURE_DATA_D3D10_X_HARDWARE_OPTIONS options = {1};
        EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D10_X_HARDWARE_OPTIONS, &options, sizeof options) == S_OK &&
               !options.ComputeShaders_Plus_RawAndStructuredBuffers_Via_Shader_4_x);
        ID3D11HullShader *h = NULL;
        ID3D11ComputeShader *c = NULL;
        ID3D11PixelShader *p = NULL;
        EXPECT(d->lpVtbl->CreateHullShader(d, hs, hs_size, NULL, &h) == E_INVALIDARG && !h);
        EXPECT(d->lpVtbl->CreateComputeShader(d, cs, cs_size, NULL, &c) == E_INVALIDARG && !c);
        EXPECT(d->lpVtbl->CreatePixelShader(d, plain, plain_size, NULL, &p) == S_OK);
        p->lpVtbl->Release(p);
        p = NULL;
        hr = d->lpVtbl->CreatePixelShader(d, gather, gather_size, NULL, &p);
        EXPECT(ten_one ? hr == S_OK : (hr == E_INVALIDARG && !p));
        ID3D11Texture2D *cubes = cube_array(d, &hr);
        EXPECT(ten_one ? hr == S_OK : (hr == E_INVALIDARG && !cubes));
        if (cubes) cubes->lpVtbl->Release(cubes);
        if (!ten_one) {
            d->lpVtbl->Release(d);
            continue;
        }

        /* Gather at 10_1. */
        ID3D11DeviceContext *ctx = NULL;
        d->lpVtbl->GetImmediateContext(d, &ctx);
        const float texels[4] = {1, 2, 3, 4};
        D3D11_TEXTURE2D_DESC td = {.Width = 2, .Height = 2, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32_FLOAT,
                                   .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
        D3D11_SUBRESOURCE_DATA init = {texels, 8, 0};
        ID3D11Texture2D *source = NULL, *target = NULL, *staging = NULL;
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, &init, &source) == S_OK);
        td.Width = td.Height = 1;
        td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
        td.BindFlags = 0;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
        ID3D11ShaderResourceView *view = NULL;
        ID3D11RenderTargetView *rtv = NULL;
        ID3D11VertexShader *v = NULL;
        ID3D11SamplerState *sampler = NULL;
        D3D11_SAMPLER_DESC sd = {.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT, .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
                                 .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP,
                                 .ComparisonFunc = D3D11_COMPARISON_NEVER, .MaxLOD = 1000.0f};
        EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)source, NULL, &view) == S_OK);
        EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
        EXPECT(d->lpVtbl->CreateVertexShader(d, vs, vs_size, NULL, &v) == S_OK);
        EXPECT(d->lpVtbl->CreateSamplerState(d, &sd, &sampler) == S_OK);
        D3D11_VIEWPORT viewport = {0, 0, 1, 1, 0, 1};
        ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
        ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx->lpVtbl->VSSetShader(ctx, v, NULL, 0);
        ctx->lpVtbl->PSSetShader(ctx, p, NULL, 0);
        ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &view);
        ctx->lpVtbl->PSSetSamplers(ctx, 0, 1, &sampler);
        ctx->lpVtbl->Draw(ctx, 4, 0);
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        const float *read = mapped.pData;
        printf("levels10: gather at 10_1 reads %g %g %g %g\n", read[0], read[1], read[2], read[3]);
        EXPECT(read[0] == 3 && read[1] == 4 && read[2] == 2 && read[3] == 1);
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
        p->lpVtbl->Release(p);
        ctx->lpVtbl->Release(ctx);
        d->lpVtbl->Release(d);
    }
    printf("levels10: ok\n");
    return 0;
}
