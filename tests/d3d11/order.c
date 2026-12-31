/* D3D11's immediate context takes calls in the order they are made, and what their pointers show then (in 32-bit programs many wait): more state than any queue holds, read back; arrays the program writes over at once; clears and copies in
 * turn; views let go right after they were set, also by another thread; and the device making resources on one thread and a deferred
 * context recording on another while the immediate context is used. */
#include <tezhip/d3d11.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)
#define C(method, ...) ctx->lpVtbl->method(ctx, __VA_ARGS__)

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
enum { concurrent_rounds = 150, sets_per_round = 400 };
static atomic_int ready;

/* Start the two workers and the immediate context together. Give each a
 * fixed workload: resource creation can queue uploads until the next flush,
 * so running it until another thread finishes makes memory use unbounded. */
static void start_together(void) {
    atomic_fetch_add(&ready, 1);
    while (atomic_load(&ready) < 3) {}
}

static ID3D11Texture2D *texture_of(UINT bind, D3D11_USAGE usage, UINT access) {
    D3D11_TEXTURE2D_DESC desc = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, usage, bind, access, 0};
    ID3D11Texture2D *made = NULL;
    return d->lpVtbl->CreateTexture2D(d, &desc, NULL, &made) == S_OK ? made : NULL;
}
static ID3D11ShaderResourceView *view_of(void) {
    ID3D11Texture2D *texture = texture_of(D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, 0);
    ID3D11ShaderResourceView *view = NULL;
    if (!texture) return NULL;
    d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)texture, NULL, &view);
    texture->lpVtbl->Release(texture);
    return view;
}

static void *release_view(void *view) {
    ID3D11ShaderResourceView *v = view;
    return v->lpVtbl->Release(v) == 0 ? NULL : view;
}
static void *make_views(void *unused) {
    (void)unused;
    start_together();
    for (int r = 0; r < concurrent_rounds; ++r) {
        ID3D11ShaderResourceView *view = view_of();
        if (!view || view->lpVtbl->Release(view) != 0) return "view";
    }
    return NULL;
}
static void *record_lists(void *unused) {
    (void)unused;
    ID3D11DeviceContext *deferred;
    start_together();
    if (d->lpVtbl->CreateDeferredContext(d, 0, &deferred) != S_OK) return "deferred";
    for (int i = 0; i < concurrent_rounds * sets_per_round; ++i) {
        float k = (float)(1 + i % 1000);
        D3D11_VIEWPORT view = {k, 0, 4, 4, 0, 1}, seen;
        UINT count = 1;
        deferred->lpVtbl->RSSetViewports(deferred, 1, &view);
        deferred->lpVtbl->RSGetViewports(deferred, &count, &seen);
        if (seen.TopLeftX != k) return "viewport";
    }
    deferred->lpVtbl->Release(deferred);
    return NULL;
}

/* State set over and over, each round's read back. */
static int rounds(int count) {
    for (int r = 0; r < count; ++r) {
        for (int k = 0; k < sets_per_round; ++k) {
            D3D11_VIEWPORT views[3];
            D3D11_RECT rects[2] = {{k, r % 100, 1000, 1000}, {k + 1, 2, 1000, 1000}};
            for (int v = 0; v < 3; ++v) views[v] = (D3D11_VIEWPORT){(float)(k + v), (float)(r % 100), 4, 4, 0, 1};
            C(RSSetViewports, 3, views);
            C(RSSetScissorRects, 2, rects);
            C(IASetPrimitiveTopology, k % 2 ? D3D11_PRIMITIVE_TOPOLOGY_LINELIST : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            memset(views, 0xff, sizeof views);
            memset(rects, 0xff, sizeof rects);
        }
        D3D11_VIEWPORT views[3];
        D3D11_RECT rects[2];
        UINT three = 3, two = 2;
        D3D11_PRIMITIVE_TOPOLOGY topology;
        C(RSGetViewports, &three, views);
        C(RSGetScissorRects, &two, rects);
        C(IAGetPrimitiveTopology, &topology);
        EXPECT(three == 3 && views[2].TopLeftX == sets_per_round + 1 && views[0].TopLeftY == (float)(r % 100));
        EXPECT(two == 2 && rects[1].left == sets_per_round && rects[0].top == r % 100 && topology == D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
    }
    return 0;
}

int main(void) {
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    EXPECT(rounds(20) == 0);

    /* Clears in turn, each copied before the next; the color is the program's again at once. */
    ID3D11Texture2D *target = texture_of(D3D11_BIND_RENDER_TARGET, D3D11_USAGE_DEFAULT, 0), *staging[8];
    ID3D11RenderTargetView *rtv;
    EXPECT(target && d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    for (int k = 0; k < 8; ++k) {
        float color[4] = {(float)k / 255, 0, 1, 1};
        EXPECT((staging[k] = texture_of(0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ)) != NULL);
        C(ClearRenderTargetView, rtv, color);
        memset(color, 0, sizeof color);
        C(CopyResource, (ID3D11Resource *)staging[k], (ID3D11Resource *)target);
    }
    for (int k = 0; k < 8; ++k) {
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(C(Map, (ID3D11Resource *)staging[k], 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        EXPECT(*(const unsigned *)mapped.pData == (0xffff0000u | (unsigned)k));
        C(Unmap, (ID3D11Resource *)staging[k], 0);
        staging[k]->lpVtbl->Release(staging[k]);
    }

    /* Views let go while the context alone holds them, on this thread and on another. */
    for (UINT k = 0; k < 100; ++k) {
        ID3D11ShaderResourceView *views[2] = {view_of(), view_of()}, *kept[2] = {views[0], views[1]}, *seen[2];
        EXPECT(views[0] && views[1]);
        C(PSSetShaderResources, k, 2, views);
        views[0] = views[1] = NULL;
        EXPECT(kept[0]->lpVtbl->Release(kept[0]) == 0);
        pthread_t thread;
        void *failed;
        EXPECT(pthread_create(&thread, NULL, release_view, kept[1]) == 0 && pthread_join(thread, &failed) == 0 && !failed);
        C(PSGetShaderResources, k, 2, seen);
        EXPECT(seen[0] == kept[0] && seen[1] == kept[1]);
        seen[0]->lpVtbl->Release(seen[0]);
        seen[1]->lpVtbl->Release(seen[1]);
    }
    /* More places than there are: refused, and nothing changes. */
    ID3D11ShaderResourceView *none[129] = {0}, *seen;
    C(PSSetShaderResources, 0, 129, none);
    C(PSGetShaderResources, 99, 1, &seen);
    EXPECT(seen != NULL);
    seen->lpVtbl->Release(seen);

    pthread_t maker, recorder;
    void *failed[2];
    EXPECT(pthread_create(&maker, NULL, make_views, NULL) == 0 && pthread_create(&recorder, NULL, record_lists, NULL) == 0);
    start_together();
    int wrong = rounds(concurrent_rounds);
    EXPECT(pthread_join(maker, &failed[0]) == 0 && pthread_join(recorder, &failed[1]) == 0);
    EXPECT(!wrong && !failed[0] && !failed[1]);

    EXPECT(d->lpVtbl->GetDeviceRemovedReason(d) == S_OK);
    ctx->lpVtbl->ClearState(ctx);
    rtv->lpVtbl->Release(rtv);
    target->lpVtbl->Release(target);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    return 0;
}
