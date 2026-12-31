/* D3D11's out-of-bounds rules (bounds.hlsl):
 * - reads past a typed view, a structured view, a texture and a constant buffer's bound bytes
 *   return 0;
 * - a vertex buffer of one element gives the draw's other vertices zeros, and an unbound slot
 *   gives every vertex zeros;
 * - a UAV store past its view leaves the buffer beyond the view untouched.
 * On a 4x2 RGBA32F target, row 0 holds the vertex checks and pixel (0, 1) the reads. */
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
static const char *directory;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/bounds.%s.dxbc", directory, name);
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

static ID3D11Buffer *buffer(UINT bytes, UINT bind, UINT misc, UINT stride, const void *data) {
    D3D11_BUFFER_DESC desc = {.ByteWidth = bytes, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = bind, .MiscFlags = misc,
                              .StructureByteStride = stride};
    D3D11_SUBRESOURCE_DATA init = {data, 0, 0};
    ID3D11Buffer *b = NULL;
    return d->lpVtbl->CreateBuffer(d, &desc, data ? &init : NULL, &b) == S_OK ? b : NULL;
}

int main(int argc, char **argv) {
    directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t vs_size, colour_size, reads_size, store_size;
    void *vs_code = load("vs_points", &vs_size), *colour_code = load("ps_colour", &colour_size), *reads_code = load("ps_reads", &reads_size),
         *store_code = load("cs_store", &store_size);
    EXPECT(vs_code && colour_code && reads_code && store_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *colour = NULL, *reads = NULL;
    ID3D11ComputeShader *store = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, colour_code, colour_size, NULL, &colour) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, reads_code, reads_size, NULL, &reads) == S_OK);
    EXPECT(d->lpVtbl->CreateComputeShader(d, store_code, store_size, NULL, &store) == S_OK);

    D3D11_TEXTURE2D_DESC td = {.Width = 4, .Height = 2, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                               .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *target = NULL, *staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    const float marker[4] = {-1, -1, -1, -1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, marker);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    D3D11_VIEWPORT viewport = {0, 0, 4, 2, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);

    /* Row 0: first every vertex from an unbound slot (zeros), then vertices 0-2 from a buffer
     * holding vertex 0 alone (vertices 1 and 2 read zeros). */
    const D3D11_INPUT_ELEMENT_DESC element = {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vs_code, vs_size, &layout) == S_OK);
    const float one_vertex[4] = {0.25f, 0.5f, 0.75f, 1};
    ID3D11Buffer *vertices = buffer(sizeof(one_vertex), D3D11_BIND_VERTEX_BUFFER, 0, 0, one_vertex);
    EXPECT(vertices);
    UINT stride = 16, offset = 0;
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->PSSetShader(ctx, colour, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 4, 0);
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vertices, &stride, &offset);
    ctx->lpVtbl->Draw(ctx, 3, 0);

    /* Pixel (0, 1): reads past each resource. */
    const float typed_data[2][4] = {{0, 0, 0, 0}, {1, 0, 0, 0}};
    const float item_data[4] = {0, 2, 0, 0};
    const float texels[2][2][4] = {{{0.5f, 0, 0, 0}, {0, 0, 0, 0}}, {{0, 0, 0, 0}, {0, 0, 0, 0}}};
    const float constants[4] = {4, 0, 0, 0};
    ID3D11Buffer *typed = buffer(sizeof(typed_data), D3D11_BIND_SHADER_RESOURCE, 0, 0, typed_data);
    ID3D11Buffer *items = buffer(sizeof(item_data), D3D11_BIND_SHADER_RESOURCE, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, item_data);
    ID3D11Buffer *values = buffer(sizeof(constants), D3D11_BIND_CONSTANT_BUFFER, 0, 0, constants);
    D3D11_TEXTURE2D_DESC small = {.Width = 2, .Height = 2, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                  .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    D3D11_SUBRESOURCE_DATA small_init = {texels, 32, 0};
    ID3D11Texture2D *image = NULL;
    EXPECT(typed && items && values && d->lpVtbl->CreateTexture2D(d, &small, &small_init, &image) == S_OK);
    ID3D11ShaderResourceView *views[3] = {NULL};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {.Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .ViewDimension = D3D11_SRV_DIMENSION_BUFFER};
    sd.Buffer.NumElements = 2;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)typed, &sd, &views[0]) == S_OK);
    sd.Format = DXGI_FORMAT_UNKNOWN;
    sd.Buffer.NumElements = 4;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)items, &sd, &views[1]) == S_OK);
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)image, NULL, &views[2]) == S_OK);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 3, views);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &values);
    ctx->lpVtbl->PSSetShader(ctx, reads, NULL, 0);
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vertices, &stride, &offset);
    D3D11_VIEWPORT lower = {0, 1, 4, 2, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &lower);
    ctx->lpVtbl->Draw(ctx, 1, 0);

    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const float *row0 = mapped.pData, *row1 = (const float *)((const char *)mapped.pData + mapped.RowPitch);
    /* MoltenVK has no null descriptors, so its draw from an unbound slot is skipped, leaving pixel 3
     * cleared. */
    float unbound = 0;
#ifdef __APPLE__
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    if (route && !strcmp(route, "vulkan")) unbound = -1;
#endif
    const float expected[4][4] = {{0.25f, 0.5f, 0.75f, 1}, {0, 0, 0, 0}, {0, 0, 0, 0}, {unbound, unbound, unbound, unbound}};
    for (int x = 0; x < 4; x++)
        for (int k = 0; k < 4; k++)
            if (row0[4 * x + k] != expected[x][k]) {
                fprintf(stderr, "vertex %d: (%g, %g, %g, %g)\n", x, row0[4 * x], row0[4 * x + 1], row0[4 * x + 2], row0[4 * x + 3]);
                return 1;
            }
    if (row1[0] != 1 || row1[1] != 2 || row1[2] != 0.5f || row1[3] != 4) {
        fprintf(stderr, "reads: (%g, %g, %g, %g), expected (1, 2, 0.5, 4)\n", row1[0], row1[1], row1[2], row1[3]);
        return 1;
    }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);

    /* Constant buffers made, bound, released and drawn with in turn, as vkd3d's runner does: each
     * draw reads its own, though a new buffer may take a released one's address. */
    for (int i = 0; i < 4; i++) {
        const float value[4] = {10.0f + i, 0, 0, 0};
        ID3D11Buffer *turn = buffer(sizeof(value), D3D11_BIND_CONSTANT_BUFFER, 0, 0, value);
        EXPECT(turn);
        ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &turn);
        turn->lpVtbl->Release(turn);
        ctx->lpVtbl->Draw(ctx, 1, 0);
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        const float *row = (const float *)((const char *)mapped.pData + mapped.RowPitch);
        if (row[3] != 10.0f + i) {
            fprintf(stderr, "turn %d: constant %g, expected %g\n", i, row[3], 10.0f + i);
            return 1;
        }
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    }

    /* A typed UAV of the first 4 of 8 elements: the store at element 5 is dropped. */
    const float filled[8] = {3, 3, 3, 3, 3, 3, 3, 3};
    ID3D11Buffer *stored = buffer(sizeof(filled), D3D11_BIND_UNORDERED_ACCESS, 0, 0, filled);
    EXPECT(stored);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = DXGI_FORMAT_R32_FLOAT, .ViewDimension = D3D11_UAV_DIMENSION_BUFFER};
    ud.Buffer.NumElements = 4;
    ID3D11UnorderedAccessView *uav = NULL;
    EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)stored, &ud, &uav) == S_OK);
    ctx->lpVtbl->CSSetShader(ctx, store, NULL, 0);
    ctx->lpVtbl->CSSetUnorderedAccessViews(ctx, 0, 1, &uav, NULL);
    ctx->lpVtbl->Dispatch(ctx, 1, 1, 1);
    D3D11_BUFFER_DESC bd = {.ByteWidth = sizeof(filled), .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Buffer *read_back = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &read_back) == S_OK);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)read_back, (ID3D11Resource *)stored);
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)read_back, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const float *words = mapped.pData;
    for (int i = 0; i < 8; i++)
        if (words[i] != (i == 1 ? 7 : 3)) {
            fprintf(stderr, "stored %d: %g\n", i, words[i]);
            return 1;
        }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)read_back, 0);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    printf("bounds: ok\n");
    return 0;
}
