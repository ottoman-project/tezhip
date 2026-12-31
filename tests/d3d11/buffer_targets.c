/* Render target views of buffers, on Metal: a buffer of 64
 * R32G32B32A32_FLOAT texels made a render target as one row.
 * - a draw over a view of the whole buffer writes every texel; a view of texels 4 to 11 writes those alone; a clear of
 *   a view clears its texels;
 * - the next draw reads what the passes wrote through a shader resource view of the same buffer (GPU order between
 *   the buffer's two bindings); a CopyResource after the passes copies it;
 * - an update of part of the buffer after a draw lands after the draw (never in place while the GPU renders to it),
 *   and a whole-buffer update keeps the buffer where its views render (it never renames);
 * - GetResource answers the buffer, GetDesc the view's description; a start Metal's linear textures cannot take
 *   (16 bytes' alignment) is DXGI_ERROR_UNSUPPORTED, as a buffer shader resource view's is.
 * Host Vulkan renders to an image it copies from the buffer and back, and takes such a start too: a clear of texels 3 to
 * 10 of an R8_UNORM view writes those bytes alone. */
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
#define TEXELS 64
#define UNSUPPORTED ((HRESULT)0x887a0004)

static const char *directory = "tests/d3d11";
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
static ID3D11Buffer *cb, *buffer, *staging;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/buffer_targets.%s.dxbc", directory, name);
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

static ID3D11RenderTargetView *view(DXGI_FORMAT format, UINT first, UINT count, HRESULT *status) {
    D3D11_RENDER_TARGET_VIEW_DESC desc;
    memset(&desc, 0, sizeof(desc));
    desc.Format = format;
    desc.ViewDimension = D3D11_RTV_DIMENSION_BUFFER;
    desc.Buffer.FirstElement = first;
    desc.Buffer.NumElements = count;
    ID3D11RenderTargetView *rtv = NULL;
    *status = d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)buffer, &desc, &rtv);
    return rtv;
}

/* Draws `colour` over `rtv`, `width` texels wide. */
static void draw(ID3D11RenderTargetView *rtv, ID3D11PixelShader *ps, UINT width, const float colour[4]) {
    struct { float colour[4]; unsigned index[4]; } constants;
    memcpy(constants.colour, colour, sizeof(constants.colour));
    memset(constants.index, 0, sizeof(constants.index));
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)cb, 0, NULL, &constants, 0, 0);
    D3D11_VIEWPORT viewport = {0, 0, (float)width, 1, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 0, NULL, NULL);
}

/* The buffer's (or `from`'s) texels, through a staging copy. */
static int read_buffer(ID3D11Buffer *from, float texels[TEXELS][4]) {
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)from);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    memcpy(texels, mapped.pData, TEXELS * 16);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    return 0;
}

static int equal(const float a[4], const float b[4]) { return !memcmp(a, b, 16); }

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D11_TARGET");
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    D3D11_BUFFER_DESC bd = {TEXELS * 16, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &buffer) == S_OK);
    HRESULT status = S_OK;
    const int vulkan = where && !strcmp(where, "vulkan");
    size_t n = 0;
    void *code = load("vs_main", &n);
    ID3D11VertexShader *vs = NULL;
    EXPECT(code && d->lpVtbl->CreateVertexShader(d, code, n, NULL, &vs) == S_OK);
    free(code);
    ID3D11PixelShader *ps_colour = NULL, *ps_read = NULL;
    code = load("ps_colour", &n);
    EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps_colour) == S_OK);
    free(code);
    code = load("ps_read", &n);
    EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps_read) == S_OK);
    free(code);
    D3D11_BUFFER_DESC cd = {32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &cd, NULL, &cb) == S_OK);
    D3D11_BUFFER_DESC sd = {TEXELS * 16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &sd, NULL, &staging) == S_OK);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &cb);

    /* The buffer starts as a pattern. */
    float pattern[TEXELS][4], texels[TEXELS][4];
    for (int i = 0; i < TEXELS; ++i) for (int k = 0; k < 4; ++k) pattern[i][k] = (float)(i * 4 + k);
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)buffer, 0, NULL, pattern, 0, 0);

    /* Views: the whole buffer, and texels 4 to 11. */
    ID3D11RenderTargetView *whole = view(DXGI_FORMAT_R32G32B32A32_FLOAT, 0, TEXELS, &status);
    EXPECT(status == S_OK && whole);
    ID3D11RenderTargetView *part = view(DXGI_FORMAT_R32G32B32A32_FLOAT, 4, 8, &status);
    EXPECT(status == S_OK && part);
    ID3D11Resource *resource = NULL;
    whole->lpVtbl->GetResource(whole, &resource);
    EXPECT(resource == (ID3D11Resource *)buffer);
    resource->lpVtbl->Release(resource);
    D3D11_RENDER_TARGET_VIEW_DESC got;
    part->lpVtbl->GetDesc(part, &got);
    EXPECT(got.ViewDimension == D3D11_RTV_DIMENSION_BUFFER && got.Format == DXGI_FORMAT_R32G32B32A32_FLOAT && got.Buffer.FirstElement == 4 &&
           got.Buffer.NumElements == 8);
    /* Too far, and a start Metal cannot take. */
    ID3D11RenderTargetView *refused = view(DXGI_FORMAT_R32G32B32A32_FLOAT, 60, 8, &status);
    EXPECT(status == E_INVALIDARG && !refused);
    refused = view(DXGI_FORMAT_R8_UNORM, 3, 8, &status);
    if (vulkan) {
        EXPECT(status == S_OK && refused);
        const float white[4] = {1, 1, 1, 1};
        ctx->lpVtbl->ClearRenderTargetView(ctx, refused, white);
        refused->lpVtbl->Release(refused);
        if (read_buffer(buffer, texels)) return 1;
        const unsigned char *now = (const unsigned char *)texels, *before = (const unsigned char *)pattern;
        for (size_t i = 0; i < sizeof texels; ++i) EXPECT(now[i] == (i >= 3 && i < 11 ? 255 : before[i]));
        ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)buffer, 0, NULL, pattern, 0, 0);
    } else {
        EXPECT(status == UNSUPPORTED && !refused);
    }

    /* A draw over the part, then the whole read back. */
    const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 1};
    draw(part, ps_colour, 8, red);
    if (read_buffer(buffer, texels)) return 1;
    for (int i = 0; i < TEXELS; ++i) EXPECT(equal(texels[i], i >= 4 && i < 12 ? red : pattern[i]));
    /* A draw over the whole buffer, then a draw reading it as a shader resource into a second buffer target. */
    draw(whole, ps_colour, TEXELS, green);
    ID3D11Buffer *second = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &second) == S_OK);
    D3D11_RENDER_TARGET_VIEW_DESC rd;
    memset(&rd, 0, sizeof(rd));
    rd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    rd.ViewDimension = D3D11_RTV_DIMENSION_BUFFER;
    rd.Buffer.NumElements = TEXELS;
    ID3D11RenderTargetView *second_view = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)second, &rd, &second_view) == S_OK);
    D3D11_SHADER_RESOURCE_VIEW_DESC srd;
    memset(&srd, 0, sizeof(srd));
    srd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    srd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    srd.Buffer.NumElements = TEXELS;
    ID3D11ShaderResourceView *srv = NULL;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)buffer, &srd, &srv) == S_OK);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &srv);
    draw(second_view, ps_read, TEXELS, blue);
    ID3D11ShaderResourceView *no_view = NULL;
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &no_view);
    if (read_buffer(second, texels)) return 1;
    for (int i = 0; i < TEXELS; ++i) EXPECT(equal(texels[i], green));
    ctx->lpVtbl->ClearRenderTargetView(ctx, part, blue);
    if (read_buffer(buffer, texels)) return 1;
    for (int i = 0; i < TEXELS; ++i) EXPECT(equal(texels[i], i >= 4 && i < 12 ? blue : green));
    /* An update of texel 0 after a draw lands after it. */
    draw(whole, ps_colour, TEXELS, red);
    D3D11_BOX box = {0, 0, 0, 16, 1, 1};
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)buffer, 0, &box, pattern[5], 0, 0);
    if (read_buffer(buffer, texels)) return 1;
    EXPECT(equal(texels[0], pattern[5]));
    for (int i = 1; i < TEXELS; ++i) EXPECT(equal(texels[i], red));
    /* A whole-buffer update while a draw is pending keeps the buffer where its views render: the next draw over the
     * part lands in the buffer read back. */
    draw(whole, ps_colour, TEXELS, blue);
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)buffer, 0, NULL, pattern, 0, 0);
    draw(part, ps_colour, 8, green);
    if (read_buffer(buffer, texels)) return 1;
    for (int i = 0; i < TEXELS; ++i) EXPECT(equal(texels[i], i >= 4 && i < 12 ? green : pattern[i]));

    srv->lpVtbl->Release(srv);
    second_view->lpVtbl->Release(second_view);
    second->lpVtbl->Release(second);
    part->lpVtbl->Release(part);
    whole->lpVtbl->Release(whole);
    ctx->lpVtbl->ClearState(ctx);
    staging->lpVtbl->Release(staging);
    cb->lpVtbl->Release(cb);
    buffer->lpVtbl->Release(buffer);
    ps_colour->lpVtbl->Release(ps_colour);
    ps_read->lpVtbl->Release(ps_read);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("buffer_targets: ok\n");
    return 0;
}
