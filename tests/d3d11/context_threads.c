#include <tezhip/d3d11.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

/* Several threads in one immediate context, whose lock leans to the thread that uses it most (src/d3d11/bias.yugo).
   Every write puts a value of its own at a place of its own, so a write lost to two threads inside at once shows in
   the readback. The rounds take the lock through its changes: one thread alone, which earns the bias; others dropping
   in on it now and then, which keeps it; all of them mixed, which ends it; and another thread alone, which takes it. */
enum { threads = 4, per_thread = 24576, cell = 16, rounds = 12 };

typedef struct {
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    ID3D11Buffer *cells;
    unsigned index, writes, pauses, round;
    atomic_uint *ready;
    unsigned parties;
    int failed;
} Work;

static uint32_t value(unsigned round, unsigned thread, unsigned i) { return round * 0x1000000u + thread * 0x100000u + i + 1; }

static void *write_cells(void *raw) {
    Work *w = raw;
    atomic_fetch_add(w->ready, 1);
    while (atomic_load(w->ready) < w->parties) {
    }
    for (unsigned i = 0; i < w->writes; ++i) {
        const uint32_t v = value(w->round, w->index, i), words[4] = {v, ~v, v ^ 0x5555u, v * 3u};
        const UINT at = (w->index * per_thread + i) * cell;
        const D3D11_BOX box = {at, 0, 0, at + cell, 1, 1};
        w->context->lpVtbl->UpdateSubresource(w->context, (ID3D11Resource *)w->cells, 0, &box, words, 0, 0);
        /* Resources with contents take the context too. */
        if (i % 64 == 63) {
            const D3D11_BUFFER_DESC desc = {.ByteWidth = cell, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_VERTEX_BUFFER};
            const D3D11_SUBRESOURCE_DATA data = {.pSysMem = words};
            ID3D11Buffer *made = NULL;
            if (w->device->lpVtbl->CreateBuffer(w->device, &desc, &data, &made) != S_OK)
                w->failed = 1;
            else
                made->lpVtbl->Release(made);
        }
        for (volatile unsigned p = 0; p < w->pauses; ++p) {
        }
    }
    return NULL;
}

int main(void) {
    D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *ctx = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    const UINT bytes = threads * per_thread * cell;
    const D3D11_BUFFER_DESC cells_desc = {.ByteWidth = bytes, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_VERTEX_BUFFER};
    const D3D11_BUFFER_DESC read_desc = {.ByteWidth = bytes, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Buffer *cells = NULL, *readback = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &cells_desc, NULL, &cells) == S_OK && d->lpVtbl->CreateBuffer(d, &read_desc, NULL, &readback) == S_OK);
    for (unsigned round = 0; round < rounds; ++round) {
        Work work[threads];
        pthread_t handles[threads];
        atomic_uint ready = 0;
        const unsigned kind = round % 4, owner = kind == 3 ? 1 + round / 4 % 3 : 0;
        const unsigned parties = kind == 0 || kind == 3 ? 1 : threads;
        for (unsigned t = 0; t < threads; ++t) {
            /* Alone; the owner with rare visitors; everyone alike. */
            unsigned writes = t == owner ? per_thread : parties == 1 ? 0 : kind == 1 ? 96 : per_thread / 4;
            work[t] = (Work){d, ctx, cells, t, writes, kind == 1 && t != owner ? 20000 : 0, round, &ready, parties, 0};
        }
        /* The main thread is the owner of its rounds, so that the bias stays with one thread over them. */
        for (unsigned t = 0; t < threads; ++t)
            if (t != 0 && work[t].writes)
                EXPECT(pthread_create(&handles[t], NULL, write_cells, &work[t]) == 0);
        if (work[0].writes)
            write_cells(&work[0]);
        for (unsigned t = 1; t < threads; ++t)
            if (work[t].writes)
                EXPECT(pthread_join(handles[t], NULL) == 0);
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)readback, (ID3D11Resource *)cells);
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)readback, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        const uint32_t *seen = mapped.pData;
        for (unsigned t = 0; t < threads; ++t) {
            EXPECT(!work[t].failed);
            for (unsigned i = 0; i < work[t].writes; ++i) {
                const uint32_t v = value(round, t, i), *at = seen + (t * per_thread + i) * 4;
                if (at[0] != v || at[1] != ~v || at[2] != (v ^ 0x5555u) || at[3] != v * 3u) {
                    fprintf(stderr, "round %u thread %u write %u: %08x, expected %08x\n", round, t, i, at[0], v);
                    return 1;
                }
            }
        }
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)readback, 0);
    }
    EXPECT(d->lpVtbl->GetDeviceRemovedReason(d) == S_OK);
    readback->lpVtbl->Release(readback);
    cells->lpVtbl->Release(cells);
    ctx->lpVtbl->Release(ctx);
    d->lpVtbl->Release(d);
    return 0;
}
