/* Buffer windows (windows.hlsl): raw and structured reads and writes inside, across and past the ends of
 * their buffers, each word bounded alone and a structure as a whole. The views end before their buffer does, so a word past
 * one would show. */
#include <tezhip/d3d11.h>
#include <string.h>
#include "windows.h"
#define EXPECT(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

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
    uint32_t words[40];
    for (uint32_t k = 0; k < 40; k++) words[k] = k < 10 ? k + 1 : 9999;
    static const uint32_t zeros[160];
    const D3D11_SUBRESOURCE_DATA filled = {words, 0, 0}, empty = {zeros, 0, 0};
    ID3D11ShaderResourceView *srv[3];
    ID3D11UnorderedAccessView *uav[3];
    ID3D11Buffer *made[3];
    for (int k = 0; k < 3; k++) {
        D3D11_BUFFER_DESC bd = {160, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, k ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, k ? 20 : 0};
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {.Format = k ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX,
                                              .BufferEx = {0, k ? 2 : 10, k ? 0 : D3D11_BUFFEREX_SRV_FLAG_RAW}};
        ID3D11Buffer *b = NULL;
        EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &filled, &b) == S_OK);
        EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)b, &sd, &srv[k]) == S_OK);
        b->lpVtbl->Release(b);
        const int raw = k < 2;
        bd.ByteWidth = k == 0 ? 4 * RESULT_WORDS : 160;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = raw ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = raw ? 0 : 20;
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN, .ViewDimension = D3D11_UAV_DIMENSION_BUFFER,
                                               .Buffer = {0, k == 0 ? RESULT_WORDS : k == 1 ? 10 : 2, raw ? D3D11_BUFFER_UAV_FLAG_RAW : 0}};
        EXPECT(d->lpVtbl->CreateBuffer(d, &bd, k ? &empty : NULL, &made[k]) == S_OK);
        EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)made[k], &ud, &uav[k]) == S_OK);
    }
    c->lpVtbl->CSSetShader(c, cs, NULL, 0);
    c->lpVtbl->CSSetShaderResources(c, 0, 3, srv);
    c->lpVtbl->CSSetUnorderedAccessViews(c, 0, 3, uav, NULL);
    c->lpVtbl->Dispatch(c, 8, 1, 1);
    static uint32_t read[3][RESULT_WORDS];
    int wrong = 0;
    for (int k = 0; k < 3; k++) {
        const UINT bytes = k == 0 ? 4 * RESULT_WORDS : 160;
        D3D11_BUFFER_DESC bd = {bytes, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
        ID3D11Buffer *staging = NULL;
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &staging) == S_OK);
        c->lpVtbl->CopyResource(c, (ID3D11Resource *)staging, (ID3D11Resource *)made[k]);
        EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        memcpy(read[k], mapped.pData, bytes);
        c->lpVtbl->Unmap(c, (ID3D11Resource *)staging, 0);
        staging->lpVtbl->Release(staging);
        // Nothing past the views.
        for (int w = 10; k && w < 40; w++) if (read[k][w]) { fprintf(stderr, "buffer %d: word %d written\n", k, w); wrong++; }
    }
    wrong += wrong_windows(read[0], read[1], read[2]);
    c->lpVtbl->ClearState(c);
    for (int k = 0; k < 3; k++) { srv[k]->lpVtbl->Release(srv[k]); uav[k]->lpVtbl->Release(uav[k]); made[k]->lpVtbl->Release(made[k]); }
    cs->lpVtbl->Release(cs);
    c->lpVtbl->Release(c);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("windows: %d wrong\n", wrong);
    return wrong != 0;
}
