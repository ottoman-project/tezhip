/* D3D11 buffers read through shader resource views (buffers.hlsl): a typed view of a DYNAMIC
 * buffer, renamed by a WRITE_DISCARD map between two draws; a raw view of a buffer allowing raw
 * views; and a structured view. Each draw writes one pixel of a 2x1 RGBA32F target. Also the view
 * rules: a raw view needs a buffer allowing them, a structured view takes no format. Then the
 * typed buffer renamed ten times a frame among versions of its storage and ring slices. */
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

static void *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/buffers.%s.dxbc", directory, name);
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

static ID3D11Buffer *buffer(ID3D11Device *d, UINT bytes, D3D11_USAGE usage, UINT misc, UINT stride, const void *data) {
    D3D11_BUFFER_DESC desc = {.ByteWidth = bytes, .Usage = usage, .BindFlags = D3D11_BIND_SHADER_RESOURCE,
                              .CPUAccessFlags = usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : 0, .MiscFlags = misc,
                              .StructureByteStride = stride};
    D3D11_SUBRESOURCE_DATA init = {data, 0, 0};
    ID3D11Buffer *b = NULL;
    return d->lpVtbl->CreateBuffer(d, &desc, data ? &init : NULL, &b) == S_OK ? b : NULL;
}

static int write_typed(ID3D11DeviceContext *ctx, ID3D11Buffer *b, float y) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
    float values[8] = {0, 0, 0, 0, 0, y, 0, 0};
    memcpy(mapped.pData, values, sizeof(values));
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)b, 0);
    return 0;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *ctx = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t vs_size, ps_size;
    void *vs_code = load(directory, "vs_main", &vs_size), *ps_code = load(directory, "ps_main", &ps_size);
    EXPECT(vs_code && ps_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);

    /* Words 2 of the raw buffer is 6.5; item 2 of the structured buffer is {7.25, 9}. */
    const float raw_words[4] = {1, 2, 6.5f, 4};
    const struct { float a; unsigned b; } entries[4] = {{0, 0}, {0, 0}, {7.25f, 9}, {0, 0}};
    ID3D11Buffer *typed = buffer(d, 32, D3D11_USAGE_DYNAMIC, 0, 0, NULL);
    ID3D11Buffer *words = buffer(d, sizeof(raw_words), D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0, raw_words);
    ID3D11Buffer *items = buffer(d, sizeof(entries), D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 8, entries);
    ID3D11Buffer *plain = buffer(d, 16, D3D11_USAGE_DEFAULT, 0, 0, raw_words);
    EXPECT(typed && words && items && plain);
    /* A structured buffer's stride divides its size. */
    EXPECT(!buffer(d, 12, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 8, entries));

    ID3D11ShaderResourceView *views[3] = {NULL}, *refused = NULL;
    D3D11_SHADER_RESOURCE_VIEW_DESC desc = {.Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .ViewDimension = D3D11_SRV_DIMENSION_BUFFER};
    desc.Buffer.FirstElement = 0;
    desc.Buffer.NumElements = 2;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)typed, &desc, &views[0]) == S_OK);
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    desc.BufferEx.FirstElement = 0;
    desc.BufferEx.NumElements = 4;
    desc.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)plain, &desc, &refused) == E_INVALIDARG && !refused);
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)words, &desc, &views[1]) == S_OK);
    desc.Format = DXGI_FORMAT_R32_FLOAT;
    desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    desc.Buffer.FirstElement = 0;
    desc.Buffer.NumElements = 4;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)items, &desc, &refused) == E_INVALIDARG && !refused);
    desc.Format = DXGI_FORMAT_UNKNOWN;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)items, &desc, &views[2]) == S_OK);
    ID3D11Resource *owner = NULL;
    views[2]->lpVtbl->GetResource(views[2], &owner);
    EXPECT(owner == (ID3D11Resource *)items);
    owner->lpVtbl->Release(owner);

    D3D11_TEXTURE2D_DESC td = {.Width = 2, .Height = 1, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                               .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *target = NULL, *staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 3, views);
    for (int pixel = 0; pixel < 2; pixel++) {
        if (write_typed(ctx, typed, pixel ? 3.5f : 1.5f)) return 1;
        D3D11_VIEWPORT viewport = {(float)pixel, 0, 1, 1, 0, 1};
        ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
        if (!pixel) {
            ctx->lpVtbl->Draw(ctx, 3, 0);
        } else {
            /* The second draw's arguments from a buffer: 3 vertices, 1 instance. */
            const unsigned arguments[4] = {3, 1, 0, 0};
            D3D11_BUFFER_DESC ad = {.ByteWidth = 16, .Usage = D3D11_USAGE_IMMUTABLE, .MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS};
            D3D11_SUBRESOURCE_DATA adata = {arguments, 0, 0};
            ID3D11Buffer *args = NULL;
            EXPECT(d->lpVtbl->CreateBuffer(d, &ad, &adata, &args) == S_OK);
            ctx->lpVtbl->DrawInstancedIndirect(ctx, args, 0);
            args->lpVtbl->Release(args);
        }
    }
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const float *p = mapped.pData;  /* read again below */
    for (int pixel = 0; pixel < 2; pixel++) {
        const float *q = p + 4 * pixel;
        float typed_y = pixel ? 3.5f : 1.5f;
        if (q[0] != typed_y || q[1] != 6.5f || q[2] != 7.25f || q[3] != 9) {
            fprintf(stderr, "pixel %d: (%g, %g, %g, %g), expected (%g, 6.5, 7.25, 9)\n", pixel, q[0], q[1], q[2], q[3], typed_y);
            return 1;
        }
    }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);

    /* Renames of the typed buffer among versions of its storage: each
     * frame writes it 10 times by WRITE_DISCARD, drawing between, each draw to a pixel of its own
     * of a 10x1 target, so the pending renames pass the 8 versions and go on in ring slices; every
     * draw must read its own write. */
    D3D11_TEXTURE2D_DESC wide = {.Width = 10, .Height = 1, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *row = NULL, *row_staging = NULL;
    ID3D11RenderTargetView *row_view = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &wide, NULL, &row) == S_OK);
    wide.Usage = D3D11_USAGE_STAGING;
    wide.BindFlags = 0;
    wide.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &wide, NULL, &row_staging) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)row, NULL, &row_view) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &row_view, NULL);
    for (int frame = 0; frame < 6; frame++) {
        for (int r = 0; r < 10; r++) {
            if (write_typed(ctx, typed, (float)(frame * 100 + r))) return 1;
            D3D11_VIEWPORT viewport = {(float)r, 0, 1, 1, 0, 1};
            ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
            ctx->lpVtbl->Draw(ctx, 3, 0);
        }
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)row_staging, (ID3D11Resource *)row);
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)row_staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        p = mapped.pData;
        for (int r = 0; r < 10; r++) {
            if (p[4 * r] != frame * 100 + r) {
                fprintf(stderr, "frame %d, draw %d: %g, expected %d\n", frame, r, p[4 * r], frame * 100 + r);
                return 1;
            }
        }
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)row_staging, 0);
    }
    row_view->lpVtbl->Release(row_view);
    row_staging->lpVtbl->Release(row_staging);
    row->lpVtbl->Release(row);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    printf("buffers: ok\n");
    return 0;
}
