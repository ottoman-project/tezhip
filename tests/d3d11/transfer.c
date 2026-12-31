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

static ID3D11Resource *resource(ID3D11Buffer *b) {
    return (ID3D11Resource *)b;
}
static ID3D11Buffer *make(ID3D11Device *d, D3D11_USAGE usage, UINT bind, UINT cpu, const void *bytes) {
    D3D11_BUFFER_DESC info = {.ByteWidth = 96, .Usage = usage, .BindFlags = bind, .CPUAccessFlags = cpu};
    D3D11_SUBRESOURCE_DATA data = {.pSysMem = bytes};
    ID3D11Buffer *b = NULL;
    if (d->lpVtbl->CreateBuffer(d, &info, bytes ? &data : NULL, &b) != S_OK)
        return NULL;
    return b;
}
int main(void) {
    D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE, chosen;
    ID3D11Device *d;
    ID3D11DeviceContext *ctx;
    /* Without a list, the default one's first level Tezhip makes: 11_0 on Metal and on Linux, 9_3 on MoltenVK; 10_0 alone, none on MoltenVK. */
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    const int metal = !route || strcmp(route, "vulkan") != 0;
#if defined(__linux__) || defined(HOST_LINUX)
    const int ten = 1;
#else
    const int ten = metal;
#endif
    (void)metal;
    const D3D_FEATURE_LEVEL first_level = ten ? D3D_FEATURE_LEVEL_11_0 : D3D_FEATURE_LEVEL_9_3;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &d, &chosen,
                             &ctx) == S_OK);
    EXPECT(d && ctx && chosen == first_level && d->lpVtbl->GetFeatureLevel(d) == first_level);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    const D3D_FEATURE_LEVEL level_10_0 = D3D_FEATURE_LEVEL_10_0;
    HRESULT made = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level_10_0, 1, D3D11_SDK_VERSION, &d, &chosen, &ctx);
    EXPECT(ten ? made == S_OK && d && ctx && chosen == D3D_FEATURE_LEVEL_10_0 : made == DXGI_ERROR_UNSUPPORTED && !d && !ctx);
    if (d) {
        ctx->lpVtbl->Release(ctx);
        EXPECT(d->lpVtbl->Release(d) == 0);
    }
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, &chosen,
                             &ctx) == S_OK);
    EXPECT(d && ctx && chosen == level && d->lpVtbl->GetFeatureLevel(d) == level);
    ID3D11DeviceContext *other;
    d->lpVtbl->GetImmediateContext(d, &other);
    EXPECT(other == ctx && other->lpVtbl->Release(other) == 1);
    uint8_t first[96], expected[96], patch[16];
    for (unsigned i = 0; i < sizeof(first); ++i)
        first[i] = (uint8_t)(i * 13 + 1);
    for (unsigned i = 0; i < sizeof(patch); ++i)
        patch[i] = (uint8_t)(201 + i);
    ID3D11Buffer *input = make(d, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, first);
    ID3D11Buffer *work = make(d, D3D11_USAGE_DEFAULT, D3D11_BIND_INDEX_BUFFER, 0, NULL);
    ID3D11Buffer *output = make(d, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, NULL);
    EXPECT(input && work && output);
    D3D11_BUFFER_DESC desc;
    output->lpVtbl->GetDesc(output, &desc);
    EXPECT(desc.ByteWidth == 96 && desc.Usage == D3D11_USAGE_STAGING &&
           desc.CPUAccessFlags == D3D11_CPU_ACCESS_READ);
    void *id = NULL;
    EXPECT(output->lpVtbl->QueryInterface(output, &IID_ID3D11Resource, &id) == S_OK && id == output);
    EXPECT(((ID3D11Resource *)id)->lpVtbl->Release(id) == 1);
    ID3D11Buffer *invalid = (ID3D11Buffer *)1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    EXPECT(d->lpVtbl->CreateBuffer(d, &desc, NULL, &invalid) == E_INVALIDARG && !invalid);
    D3D11_MAPPED_SUBRESOURCE mapped = {0};
    EXPECT(ctx->lpVtbl->Map(ctx, resource(input), 0, D3D11_MAP_READ, 0, &mapped) == E_INVALIDARG &&
           !mapped.pData);
    ctx->lpVtbl->CopyResource(ctx, resource(work), resource(input));
    D3D11_BOX box = {8, 0, 0, 24, 1, 1};
    ctx->lpVtbl->UpdateSubresource(ctx, resource(work), 0, &box, patch, 0, 0);
    memcpy(expected, first, 96);
    memcpy(expected + 8, patch, 16);
    memset(patch, 0, sizeof(patch));
    D3D11_BOX range = {33, 0, 0, 59, 1, 1};
    ctx->lpVtbl->CopySubresourceRegion(ctx, resource(work), 0, 49, 0, 0, resource(input), 0, &range);
    memcpy(expected + 49, first + 33, 26);
    ctx->lpVtbl->CopyResource(ctx, resource(output), resource(work));
    EXPECT(input->lpVtbl->Release(input) == 0 && work->lpVtbl->Release(work) == 0);
    ctx->lpVtbl->Flush(ctx);
    HRESULT hr =
        ctx->lpVtbl->Map(ctx, resource(output), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
        hr = ctx->lpVtbl->Map(ctx, resource(output), 0, D3D11_MAP_READ, 0, &mapped);
    EXPECT(hr == S_OK && mapped.RowPitch == 96 && memcmp(mapped.pData, expected, 96) == 0);
    D3D11_MAPPED_SUBRESOURCE duplicate;
    EXPECT(ctx->lpVtbl->Map(ctx, resource(output), 0, D3D11_MAP_READ, 0, &duplicate) == E_INVALIDARG &&
           !duplicate.pData);
    ctx->lpVtbl->Unmap(ctx, resource(output), 0);

    // WRITE_DISCARD must preserve the backing of earlier recorded copies.
    ID3D11Buffer *dynamic =
        make(d, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, first);
    EXPECT(dynamic);
    ctx->lpVtbl->CopyResource(ctx, resource(output), resource(dynamic));
    EXPECT(ctx->lpVtbl->Map(ctx, resource(dynamic), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
    memset(mapped.pData, 0x71, 96);
    ctx->lpVtbl->Unmap(ctx, resource(dynamic), 0);
    EXPECT(ctx->lpVtbl->Map(ctx, resource(output), 0, D3D11_MAP_READ, 0, &mapped) == S_OK &&
           !memcmp(mapped.pData, first, 96));
    ctx->lpVtbl->Unmap(ctx, resource(output), 0);
    ctx->lpVtbl->CopyResource(ctx, resource(output), resource(dynamic));
    EXPECT(dynamic->lpVtbl->Release(dynamic) == 0);
    EXPECT(ctx->lpVtbl->Map(ctx, resource(output), 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    for (unsigned i = 0; i < 96; ++i)
        EXPECT(((uint8_t *)mapped.pData)[i] == 0x71);
    ctx->lpVtbl->Unmap(ctx, resource(output), 0);
    EXPECT(d->lpVtbl->GetDeviceRemovedReason(d) == S_OK);
    d->lpVtbl->Release(d);
    EXPECT(ctx->lpVtbl->Release(ctx) == 0);
    ID3D11Device *parent;
    output->lpVtbl->GetDevice(output, &parent);
    EXPECT(parent && parent->lpVtbl->GetDeviceRemovedReason(parent) == S_OK);
    EXPECT(output->lpVtbl->Release(output) == 0 && parent->lpVtbl->Release(parent) == 0);
    return 0;
}
