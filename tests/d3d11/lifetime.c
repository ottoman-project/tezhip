/* Buffers released while submissions that read them are in flight:
 * dedicated storage is kept by its own last-use stamp and buried until that serial retires, not
 * held in the submission. Each draw writes one pixel of a 64x1 RGBA32F target from a vertex
 * buffer and two immutable constant buffers of its own, which the next draw's bindings release
 * (their last references), and from a DEFAULT constant buffer renamed by a whole-buffer update
 * every draw while earlier draws read it. Buffers made and released between draws reuse the
 * memory. Several frames, each flushed without waiting, and every pixel checked. Under the
 * validation layer (tests/validate.py), host Vulkan would report a buffer destroyed in use.
 * Then a vertex buffer written under a WRITE_NO_OVERWRITE map (which does not rename it) between
 * draws from it, which apply's vertex checks need not repeat: both draws land. */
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

enum { width = 64, frames = 6 };

static void *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/stages.%s.dxbc", directory, name);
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

static ID3D11Buffer *buffer(ID3D11Device *d, UINT bind, D3D11_USAGE usage, const void *data, UINT bytes) {
    D3D11_BUFFER_DESC desc = {bytes, usage, bind, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA initial = {data, 0, 0};
    ID3D11Buffer *b = NULL;
    return d->lpVtbl->CreateBuffer(d, &desc, data ? &initial : NULL, &b) == S_OK ? b : NULL;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *ctx = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);

    size_t vn = 0, pn = 0;
    void *vcode = load(directory, "vs_plain", &vn), *pcode = load(directory, "ps_constants", &pn);
    EXPECT(vcode && pcode);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vcode, vn, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, pcode, pn, NULL, &ps) == S_OK);
    D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vcode, vn, &layout) == S_OK);

    D3D11_TEXTURE2D_DESC td = {width, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *target = NULL, *staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);

    /* c (b5) is DEFAULT, updated whole before every draw while earlier draws read it. */
    float zeros[4] = {0, 0, 0, 0};
    ID3D11Buffer *renamed = buffer(d, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DEFAULT, zeros, 16);
    EXPECT(renamed);
    for (int frame = 0; frame < frames; frame++) {
        const float clear[4] = {-1, -1, -1, -1};
        ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
        D3D11_VIEWPORT viewport = {0, 0, width, 1, 0, 1};
        ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
        ctx->lpVtbl->IASetInputLayout(ctx, layout);
        ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
        ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
        for (int i = 0; i < width; i++) {
            float vertex[3] = {(i + 0.5f) / width * 2.0f - 1.0f, 0.0f, (float)(frame * 1000 + i + 1)};
            float a[4] = {(float)(100 + i), 0, 0, 0}, b[4] = {(float)(200 + i), 0, 0, 0}, c[4] = {(float)(300 + i), 0, 0, 0};
            ID3D11Buffer *vb = buffer(d, D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, vertex, sizeof(vertex));
            ID3D11Buffer *ca = buffer(d, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_IMMUTABLE, a, 16);
            ID3D11Buffer *cb = buffer(d, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_IMMUTABLE, b, 16);
            EXPECT(vb && ca && cb);
            UINT stride = sizeof(vertex), offset = 0;
            ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &stride, &offset);
            ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &ca);
            ctx->lpVtbl->PSSetConstantBuffers(ctx, 2, 1, &cb);
            ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)renamed, 0, NULL, c, 0, 0);
            ctx->lpVtbl->PSSetConstantBuffers(ctx, 5, 1, &renamed);
            /* The bindings hold them now; the next draw's binding releases the last references. */
            vb->lpVtbl->Release(vb);
            ca->lpVtbl->Release(ca);
            cb->lpVtbl->Release(cb);
            ctx->lpVtbl->Draw(ctx, 1, 0);
            /* Memory made and released between draws, which a freed buffer's could come back as. */
            float junk[64];
            for (int k = 0; k < 64; k++) junk[k] = -7.0f;
            ID3D11Buffer *churn = buffer(d, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_IMMUTABLE, junk, sizeof(junk));
            EXPECT(churn);
            churn->lpVtbl->Release(churn);
        }
        ctx->lpVtbl->Flush(ctx);
        if (frame + 1 < frames) continue;
        ctx->lpVtbl->ClearState(ctx);
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        const float *pixels = mapped.pData;
        for (int i = 0; i < width; i++) {
            const float *p = pixels + i * 4;
            if (p[0] != 100 + i || p[1] != 200 + i || p[2] != 300 + i || p[3] != frame * 1000 + i + 1) {
                fprintf(stderr, "pixel %d: %g %g %g %g\n", i, p[0], p[1], p[2], p[3]);
                return 1;
            }
        }
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    }
    /* A dynamic vertex buffer of two vertices: pixel 0 drawn from vertex 0, then vertex 1 written
     * to pixel 1 under a NO_OVERWRITE map and drawn after Unmap. */
    {
        D3D11_BUFFER_DESC desc = {24, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        float two[6] = {0.5f / width * 2.0f - 1.0f, 0.0f, 11.0f, 0.9f, 0.0f, 0.0f};
        D3D11_SUBRESOURCE_DATA initial = {two, 0, 0};
        ID3D11Buffer *dynamic = NULL;
        EXPECT(d->lpVtbl->CreateBuffer(d, &desc, &initial, &dynamic) == S_OK);
        const float clear[4] = {-1, -1, -1, -1};
        ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, clear);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
        D3D11_VIEWPORT viewport = {0, 0, width, 1, 0, 1};
        ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
        ctx->lpVtbl->IASetInputLayout(ctx, layout);
        ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
        ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
        ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
        float a[4] = {1, 0, 0, 0};
        ID3D11Buffer *constants = buffer(d, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_IMMUTABLE, a, 16);
        EXPECT(constants);
        ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &constants);
        ctx->lpVtbl->PSSetConstantBuffers(ctx, 2, 1, &constants);
        ctx->lpVtbl->PSSetConstantBuffers(ctx, 5, 1, &constants);
        UINT stride = 12, offset = 0;
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &dynamic, &stride, &offset);
        ctx->lpVtbl->Draw(ctx, 1, 0);
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)dynamic, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped) == S_OK);
        float *vertex1 = (float *)mapped.pData + 3;
        vertex1[0] = 1.5f / width * 2.0f - 1.0f;
        vertex1[1] = 0.0f;
        vertex1[2] = 22.0f;
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)dynamic, 0);
        ctx->lpVtbl->Draw(ctx, 1, 1);
        ctx->lpVtbl->ClearState(ctx);
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        const float *pixels = mapped.pData;
        EXPECT(pixels[3] == 11.0f && pixels[4 + 3] == 22.0f);
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
        constants->lpVtbl->Release(constants);
        dynamic->lpVtbl->Release(dynamic);
    }
    renamed->lpVtbl->Release(renamed);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    layout->lpVtbl->Release(layout);
    ps->lpVtbl->Release(ps);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    free(vcode);
    free(pcode);
    printf("lifetime: ok\n");
    return 0;
}
