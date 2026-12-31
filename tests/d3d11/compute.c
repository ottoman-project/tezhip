/* D3D11 compute (compute.hlsl): a dispatch writing a typed buffer UAV from a typed view and a
 * constant buffer, a raw UAV, a structured UAV and a 2D texture UAV; then a second dispatch reading
 * the first's output through a view, which it must see. Every element is read back. */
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

enum { THREADS = 8 };

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static void *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/compute.%s.dxbc", directory, name);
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

static ID3D11UnorderedAccessView *buffer_uav(ID3D11Buffer *b, DXGI_FORMAT format, UINT count, UINT flags) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC desc = {.Format = format, .ViewDimension = D3D11_UAV_DIMENSION_BUFFER};
    desc.Buffer.FirstElement = 0;
    desc.Buffer.NumElements = count;
    desc.Buffer.Flags = flags;
    ID3D11UnorderedAccessView *v = NULL;
    return d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)b, &desc, &v) == S_OK ? v : NULL;
}

/* Copies `b` into a staging buffer and returns its words in `out`. */
static int read_buffer(ID3D11Buffer *b, UINT bytes, void *out) {
    D3D11_BUFFER_DESC desc = {.ByteWidth = bytes, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Buffer *staging = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &desc, NULL, &staging) == S_OK);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)b);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    memcpy(out, mapped.pData, bytes);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    staging->lpVtbl->Release(staging);
    return 0;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t write_size, read_size;
    void *write_code = load(directory, "cs_write", &write_size), *read_code = load(directory, "cs_read", &read_size);
    EXPECT(write_code && read_code);
    ID3D11ComputeShader *writer = NULL, *reader = NULL;
    EXPECT(d->lpVtbl->CreateComputeShader(d, write_code, write_size, NULL, &writer) == S_OK);
    EXPECT(d->lpVtbl->CreateComputeShader(d, read_code, read_size, NULL, &reader) == S_OK);

    float inputs[THREADS][4];
    for (int i = 0; i < THREADS; i++) inputs[i][0] = 0.5f + i, inputs[i][1] = inputs[i][2] = inputs[i][3] = 0;
    const unsigned scale[4] = {3, 0, 0, 0};
    ID3D11Buffer *input = buffer(sizeof(inputs), D3D11_BIND_SHADER_RESOURCE, 0, 0, inputs);
    ID3D11Buffer *constants = buffer(16, D3D11_BIND_CONSTANT_BUFFER, 0, 0, scale);
    ID3D11Buffer *typed = buffer(THREADS * 4, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0, 0, NULL);
    ID3D11Buffer *words = buffer(THREADS * 4, D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0, NULL);
    ID3D11Buffer *items = buffer(THREADS * 4, D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, NULL);
    ID3D11Buffer *doubled = buffer(THREADS * 4, D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, NULL);
    EXPECT(input && constants && typed && words && items && doubled);
    /* Dynamic buffers take no UAVs. */
    D3D11_BUFFER_DESC dynamic = {.ByteWidth = 16, .Usage = D3D11_USAGE_DYNAMIC, .BindFlags = D3D11_BIND_UNORDERED_ACCESS,
                                 .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE};
    ID3D11Buffer *refused = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &dynamic, NULL, &refused) == E_INVALIDARG && !refused);

    D3D11_TEXTURE2D_DESC td = {.Width = THREADS, .Height = 1, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                               .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_UNORDERED_ACCESS};
    ID3D11Texture2D *image = NULL, *image_staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &image) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &image_staging) == S_OK);

    ID3D11ShaderResourceView *input_view = NULL, *typed_view = NULL;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {.Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .ViewDimension = D3D11_SRV_DIMENSION_BUFFER};
    sd.Buffer.FirstElement = 0;
    sd.Buffer.NumElements = THREADS;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)input, &sd, &input_view) == S_OK);
    sd.Format = DXGI_FORMAT_R32_FLOAT;
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)typed, &sd, &typed_view) == S_OK);
    ID3D11UnorderedAccessView *uavs[4] = {
        buffer_uav(typed, DXGI_FORMAT_R32_FLOAT, THREADS, 0),
        buffer_uav(words, DXGI_FORMAT_R32_TYPELESS, THREADS, D3D11_BUFFER_UAV_FLAG_RAW),
        buffer_uav(items, DXGI_FORMAT_UNKNOWN, THREADS, 0),
        NULL,
    };
    EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)image, NULL, &uavs[3]) == S_OK);
    EXPECT(uavs[0] && uavs[1] && uavs[2]);
    /* A raw view needs a buffer allowing raw views. */
    EXPECT(!buffer_uav(items, DXGI_FORMAT_R32_TYPELESS, THREADS, D3D11_BUFFER_UAV_FLAG_RAW));

    ctx->lpVtbl->CSSetShader(ctx, writer, NULL, 0);
    ctx->lpVtbl->CSSetConstantBuffers(ctx, 0, 1, &constants);
    ctx->lpVtbl->CSSetShaderResources(ctx, 0, 1, &input_view);
    ctx->lpVtbl->CSSetUnorderedAccessViews(ctx, 0, 4, uavs, NULL);
    ID3D11UnorderedAccessView *got = NULL;
    ctx->lpVtbl->CSGetUnorderedAccessViews(ctx, 2, 1, &got);
    EXPECT(got == uavs[2]);
    got->lpVtbl->Release(got);
    ctx->lpVtbl->Dispatch(ctx, THREADS / 4, 1, 1);

    /* The second dispatch reads the typed output through a view; the UAV is unbound first. */
    ID3D11UnorderedAccessView *none[4] = {NULL}, *doubled_uav = buffer_uav(doubled, DXGI_FORMAT_UNKNOWN, THREADS, 0);
    EXPECT(doubled_uav);
    ctx->lpVtbl->CSSetUnorderedAccessViews(ctx, 0, 4, none, NULL);
    ctx->lpVtbl->CSSetShader(ctx, reader, NULL, 0);
    ctx->lpVtbl->CSSetShaderResources(ctx, 0, 1, &typed_view);
    ctx->lpVtbl->CSSetUnorderedAccessViews(ctx, 0, 1, &doubled_uav, NULL);
    /* One workgroup, its counts read from an argument buffer. */
    const unsigned groups[4] = {0, 1, 1, 1};
    ID3D11Buffer *args = buffer(16, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0, groups);
    EXPECT(args);
    ctx->lpVtbl->DispatchIndirect(ctx, args, 4);

    float typed_out[THREADS], doubled_out[THREADS];
    unsigned raw_out[THREADS], item_out[THREADS];
    if (read_buffer(typed, sizeof(typed_out), typed_out) || read_buffer(words, sizeof(raw_out), raw_out) ||
        read_buffer(items, sizeof(item_out), item_out) || read_buffer(doubled, sizeof(doubled_out), doubled_out))
        return 1;
    for (int i = 0; i < THREADS; i++) {
        float expected = (0.5f + i) * 3;
        if (typed_out[i] != expected || raw_out[i] != 100u + i || item_out[i] != 2u * i || doubled_out[i] != expected * 2) {
            fprintf(stderr, "thread %d: typed %g raw %u item %u doubled %g\n", i, typed_out[i], raw_out[i], item_out[i], doubled_out[i]);
            return 1;
        }
    }
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)image_staging, (ID3D11Resource *)image);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)image_staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const float *texels = mapped.pData;
    for (int i = 0; i < THREADS; i++) {
        const float *p = texels + 4 * i;
        if (p[0] != (float)i || p[1] != 1 || p[2] != 2 || p[3] != 3) {
            fprintf(stderr, "texel %d: %g %g %g %g\n", i, p[0], p[1], p[2], p[3]);
            return 1;
        }
    }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)image_staging, 0);

    /* Clears: a raw UAV to a word, a typed R32_FLOAT one to 1.5's bits, the texture to colours. */
    const unsigned seven[4] = {7, 0, 0, 0}, bits[4] = {0x3fc00000, 0, 0, 0};
    const float colour[4] = {1.5f, 2.5f, 3.5f, 4.5f};
    ctx->lpVtbl->ClearUnorderedAccessViewUint(ctx, uavs[1], seven);
    ctx->lpVtbl->ClearUnorderedAccessViewUint(ctx, uavs[0], bits);
    ctx->lpVtbl->ClearUnorderedAccessViewFloat(ctx, uavs[3], colour);
    if (read_buffer(words, sizeof(raw_out), raw_out) || read_buffer(typed, sizeof(typed_out), typed_out)) return 1;
    for (int i = 0; i < THREADS; i++) {
        if (raw_out[i] != 7 || typed_out[i] != 1.5f) {
            fprintf(stderr, "cleared %d: raw %u typed %g\n", i, raw_out[i], typed_out[i]);
            return 1;
        }
    }
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)image_staging, (ID3D11Resource *)image);
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)image_staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    texels = mapped.pData;
    for (int i = 0; i < THREADS * 4; i++) EXPECT(texels[i] == colour[i % 4]);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)image_staging, 0);

    /* A counter UAV bound with an initial count of 5, copied out at byte 4. */
    ID3D11Buffer *counted = buffer(THREADS * 4, D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, NULL);
    ID3D11Buffer *count = buffer(16, D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0, NULL);
    ID3D11UnorderedAccessView *counter_uav = buffer_uav(counted, DXGI_FORMAT_UNKNOWN, THREADS, D3D11_BUFFER_UAV_FLAG_COUNTER);
    EXPECT(counted && count && counter_uav);
    const UINT initial = 5;
    ctx->lpVtbl->CSSetUnorderedAccessViews(ctx, 0, 1, &counter_uav, &initial);
    ctx->lpVtbl->CopyStructureCount(ctx, count, 4, counter_uav);
    unsigned counts[4];
    if (read_buffer(count, sizeof(counts), counts)) return 1;
    EXPECT(counts[1] == 5);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    printf("compute: ok\n");
    return 0;
}
