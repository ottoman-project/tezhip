#include <tezhip/d3d11.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

/* Exercises the D3D11 upload ring through the consumer ABI. WRITE_DISCARD maps of
   a pending buffer move its contents into ring slices. With work retiring every
   eight writes, chunks recycle. With no retirement, 160 renames of 256 KiB exceed
   the 32 MiB ring and fall back to dedicated buffers. Every copy reads the end of
   the slice, so a wrong slice offset shows in the readback. */
enum { slice = 256 * 1024, rounds = 160, probe = 16, large = 2 * 1024 * 1024 };

static ID3D11Resource *resource(ID3D11Buffer *b) { return (ID3D11Resource *)b; }

static ID3D11Buffer *make(ID3D11Device *d, UINT bytes, D3D11_USAGE usage, UINT bind, UINT cpu) {
    D3D11_BUFFER_DESC info = {.ByteWidth = bytes, .Usage = usage, .BindFlags = bind, .CPUAccessFlags = cpu};
    ID3D11Buffer *b = NULL;
    return d->lpVtbl->CreateBuffer(d, &info, NULL, &b) == S_OK ? b : NULL;
}

static uint8_t pattern(unsigned value, size_t index) { return (uint8_t)(value * 7u + index % 251u); }

static void fill(uint8_t *bytes, size_t count, unsigned value) {
    for (size_t i = 0; i < count; ++i)
        bytes[i] = pattern(value, i);
}

/* Submits everything recorded so far and waits for it to retire. */
static int finish(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    D3D11_QUERY_DESC desc = {D3D11_QUERY_EVENT, 0};
    ID3D11Query *event = NULL;
    EXPECT(d->lpVtbl->CreateQuery(d, &desc, &event) == S_OK);
    ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)event);
    ctx->lpVtbl->Flush(ctx);
    HRESULT hr;
    while ((hr = ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)event, NULL, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH)) ==
           S_FALSE) {
        struct timespec pause = {0, 100000};
        nanosleep(&pause, NULL);
    }
    event->lpVtbl->Release(event);
    EXPECT(hr == S_OK);
    return 0;
}

static int discard(ID3D11DeviceContext *ctx, ID3D11Buffer *b, unsigned value) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, resource(b), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK && mapped.pData);
    fill(mapped.pData, slice, value);
    ctx->lpVtbl->Unmap(ctx, resource(b), 0);
    return 0;
}

static ID3D11Texture2D *linear(ID3D11Device *d, UINT width, UINT height) {
    D3D11_TEXTURE2D_DESC desc = {.Width = width, .Height = height, .MipLevels = 1, .ArraySize = 1,
                                 .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                                 .Usage = D3D11_USAGE_STAGING,
                                 .CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE};
    ID3D11Texture2D *t = NULL;
    return d->lpVtbl->CreateTexture2D(d, &desc, NULL, &t) == S_OK ? t : NULL;
}

/* Copies between linear textures. At 64 texels a row fills its pitch, so whole rows
   move in one copy; at 8 texels each row is copied on its own. A full copy is
   followed by rows 1 and 2 copied onto rows 2 and 3. */
static int linear_copies(ID3D11Device *d, ID3D11DeviceContext *ctx, UINT width) {
    enum { rows = 4 };
    ID3D11Texture2D *from = linear(d, width, rows), *to = linear(d, width, rows);
    EXPECT(from && to);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)from, 0, D3D11_MAP_WRITE, 0, &mapped) == S_OK);
    for (UINT y = 0; y < rows; ++y)
        fill((uint8_t *)mapped.pData + y * mapped.RowPitch, width * 4, 40 + y);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)from, 0);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)to, (ID3D11Resource *)from);
    const D3D11_BOX rows12 = {0, 1, 0, width, 3, 1};
    ctx->lpVtbl->CopySubresourceRegion(ctx, (ID3D11Resource *)to, 0, 0, 2, 0, (ID3D11Resource *)from, 0, &rows12);
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)to, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const unsigned source_row[rows] = {0, 1, 1, 2};
    for (UINT y = 0; y < rows; ++y)
        for (UINT i = 0; i < width * 4; ++i)
            if (((const uint8_t *)mapped.pData)[y * mapped.RowPitch + i] != pattern(40 + source_row[y], i)) {
                fprintf(stderr, "width %u row %u byte %u differs\n", width, y, i);
                return 1;
            }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)to, 0);
    from->lpVtbl->Release(from);
    to->lpVtbl->Release(to);
    return 0;
}

static void *release(void *buffer) {
    ((ID3D11Buffer *)buffer)->lpVtbl->Release(buffer);
    return NULL;
}

int main(void) {
    D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *ctx = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) ==
           S_OK);
    ID3D11Buffer *dynamic = make(d, slice, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE);
    ID3D11Buffer *probes = make(d, (2 * rounds + 1) * probe, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ);
    EXPECT(dynamic && probes);
    const D3D11_BOX tail = {slice - probe, 0, 0, slice, 1, 1};
    for (unsigned phase = 0; phase < 2; ++phase) {
        for (unsigned i = 0; i < rounds; ++i) {
            unsigned value = phase * rounds + i;
            EXPECT(discard(ctx, dynamic, value) == 0);
            ctx->lpVtbl->CopySubresourceRegion(ctx, resource(probes), 0, value * probe, 0, 0, resource(dynamic), 0,
                                               &tail);
            if (phase == 1 && i % 8 == 7)
                EXPECT(finish(d, ctx) == 0);
        }
        EXPECT(finish(d, ctx) == 0);
    }

    /* NO_OVERWRITE writes the current contents in place, in a range no pending copy reads. */
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, resource(dynamic), 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped) == S_OK);
    fill(mapped.pData, probe, 999);
    ctx->lpVtbl->Unmap(ctx, resource(dynamic), 0);
    const D3D11_BOX head = {0, 0, 0, probe, 1, 1};
    ctx->lpVtbl->CopySubresourceRegion(ctx, resource(probes), 0, 2 * rounds * probe, 0, 0, resource(dynamic), 0, &head);

    /* A sliced buffer released on another thread drops only its lease. */
    ID3D11Buffer *other = make(d, slice, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE);
    EXPECT(other && discard(ctx, other, 1) == 0);
    ctx->lpVtbl->CopySubresourceRegion(ctx, resource(probes), 0, 0, 0, 0, resource(other), 0, &tail);
    EXPECT(discard(ctx, other, 2) == 0);
    pthread_t thread;
    EXPECT(pthread_create(&thread, NULL, release, other) == 0 && pthread_join(thread, NULL) == 0);
    /* The probe the released buffer overwrote is rewritten from the original buffer. */
    EXPECT(discard(ctx, dynamic, 0) == 0);
    ctx->lpVtbl->CopySubresourceRegion(ctx, resource(probes), 0, 0, 0, 0, resource(dynamic), 0, &tail);
    EXPECT(finish(d, ctx) == 0);

    EXPECT(ctx->lpVtbl->Map(ctx, resource(probes), 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const uint8_t *seen = mapped.pData;
    for (unsigned value = 0; value < 2 * rounds; ++value)
        for (unsigned k = 0; k < probe; ++k)
            if (seen[value * probe + k] != pattern(value, slice - probe + k)) {
                fprintf(stderr, "write %u byte %u: got %u, expected %u\n", value, k, seen[value * probe + k],
                        pattern(value, slice - probe + k));
                return 1;
            }
    for (unsigned k = 0; k < probe; ++k)
        EXPECT(seen[2 * rounds * probe + k] == pattern(999, k));
    ctx->lpVtbl->Unmap(ctx, resource(probes), 0);

    /* An UpdateSubresource larger than a ring slice stages through a dedicated buffer. */
    uint8_t *bytes = malloc(large);
    EXPECT(bytes);
    fill(bytes, large, 77);
    ID3D11Buffer *target = make(d, large, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0);
    ID3D11Buffer *readback = make(d, large, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ);
    EXPECT(target && readback);
    ctx->lpVtbl->UpdateSubresource(ctx, resource(target), 0, NULL, bytes, 0, 0);
    ctx->lpVtbl->CopyResource(ctx, resource(readback), resource(target));
    EXPECT(ctx->lpVtbl->Map(ctx, resource(readback), 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    EXPECT(memcmp(mapped.pData, bytes, large) == 0);
    ctx->lpVtbl->Unmap(ctx, resource(readback), 0);
    free(bytes);

    EXPECT(linear_copies(d, ctx, 64) == 0 && linear_copies(d, ctx, 8) == 0);

    readback->lpVtbl->Release(readback);
    target->lpVtbl->Release(target);
    probes->lpVtbl->Release(probes);
    dynamic->lpVtbl->Release(dynamic);
    EXPECT(d->lpVtbl->GetDeviceRemovedReason(d) == S_OK);
    ctx->lpVtbl->Release(ctx);
    d->lpVtbl->Release(d);
    return 0;
}
