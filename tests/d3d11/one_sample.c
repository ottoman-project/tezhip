/* Multisample views (TEXTURE2DMS, TEXTURE2DMSARRAY) of textures of one sample read by a shader's multisampled textures: their texels, sizes and one sample, zeros outside, beside a 4x texture. With TEXTURE2D and
 * TEXTURE2DARRAY views in their place, the same. Metal alone: host Vulkan binds such views as nothing. */
#include <tezhip/d3d11.h>
#include <stdlib.h>
#include "one_sample.h"
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

int main(int argc, char **argv) {
    EXPECT(argc == 2);
    FILE *f = fopen(argv[1], "rb");
    static char code[65536];
    EXPECT(f);
    const size_t size = fread(code, 1, sizeof code, f);
    fclose(f);
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *c = NULL;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &c) == S_OK);
    ID3D11ComputeShader *cs = NULL;
    EXPECT(d->lpVtbl->CreateComputeShader(d, code, size, NULL, &cs) == S_OK);

    D3D11_TEXTURE2D_DESC td = {2, 2, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA one = {plain_texels, 8, 0}, two[2] = {{layer_texels[0], 8, 0}, {layer_texels[1], 8, 0}};
    ID3D11Texture2D *plain = NULL, *layers = NULL, *many = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, &one, &plain) == S_OK);
    td.ArraySize = 2;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, two, &layers) == S_OK);
    td.ArraySize = 1;
    td.SampleDesc.Count = 4;
    td.BindFlags |= D3D11_BIND_RENDER_TARGET;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &many) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    const float sevens[4] = {7, 7, 7, 7};
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)many, NULL, &rtv) == S_OK);
    c->lpVtbl->ClearRenderTargetView(c, rtv, sevens);

    D3D11_BUFFER_DESC bd = {4 * WORDS, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    D3D11_BUFFER_DESC sd = {4 * WORDS, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D11_UAV_DIMENSION_BUFFER,
                                           .Buffer = {0, WORDS, D3D11_BUFFER_UAV_FLAG_RAW}};
    ID3D11Buffer *buffer = NULL, *staging = NULL;
    ID3D11UnorderedAccessView *uav = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &buffer) == S_OK && d->lpVtbl->CreateBuffer(d, &sd, NULL, &staging) == S_OK);
    EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)buffer, &ud, &uav) == S_OK);

    int wrong = 0;
    for (int kind = 0; kind < 2; kind++) {
        D3D11_SHADER_RESOURCE_VIEW_DESC flat = {.Format = DXGI_FORMAT_R32_FLOAT, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS};
        D3D11_SHADER_RESOURCE_VIEW_DESC deep = {.Format = DXGI_FORMAT_R32_FLOAT, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY,
                                                .Texture2DMSArray = {0, 2}};
        if (kind == 1) {
            flat.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            flat.Texture2D = (D3D11_TEX2D_SRV){0, 1};
            deep.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            deep.Texture2DArray = (D3D11_TEX2D_ARRAY_SRV){0, 1, 0, 2};
        }
        ID3D11ShaderResourceView *views[3] = {NULL};
        EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)plain, &flat, &views[0]) == S_OK);
        EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)layers, &deep, &views[1]) == S_OK);
        EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)many, NULL, &views[2]) == S_OK);
        const UINT zeros[4] = {0};
        c->lpVtbl->ClearUnorderedAccessViewUint(c, uav, zeros);
        c->lpVtbl->CSSetShader(c, cs, NULL, 0);
        c->lpVtbl->CSSetShaderResources(c, 0, 3, views);
        c->lpVtbl->CSSetUnorderedAccessViews(c, 0, 1, &uav, NULL);
        c->lpVtbl->Dispatch(c, 1, 1, 1);
        c->lpVtbl->CopyResource(c, (ID3D11Resource *)staging, (ID3D11Resource *)buffer);
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        const int bad = wrong_words(mapped.pData);
        printf("one_sample: %s views: %d wrong words\n", kind ? "plain" : "multisample", bad);
        wrong += bad;
        c->lpVtbl->Unmap(c, (ID3D11Resource *)staging, 0);
        c->lpVtbl->ClearState(c);
        for (int k = 0; k < 3; k++) views[k]->lpVtbl->Release(views[k]);
    }
    uav->lpVtbl->Release(uav);
    buffer->lpVtbl->Release(buffer);
    staging->lpVtbl->Release(staging);
    rtv->lpVtbl->Release(rtv);
    plain->lpVtbl->Release(plain);
    layers->lpVtbl->Release(layers);
    many->lpVtbl->Release(many);
    cs->lpVtbl->Release(cs);
    c->lpVtbl->Release(c);
    EXPECT(d->lpVtbl->Release(d) == 0);
    return wrong != 0;
}
