/* D3D11.3 and 11.4's fences: both targets.
 * - A fence starts at its initial value; ID3D11DeviceContext4::Signal after a copy gives the value once the copy has
 *   completed, which GetCompletedValue and SetEventOnCompletion (an event and NULL) see.
 * - An event set for a value before its Signal is signaled after it, by libtezhip_dxgi's waiter.
 * - Wait for a value this device signaled returns at once; a deferred context refuses Signal and Wait.
 * - Flush1's event is signaled once the flushed work completes, and IDXGIDevice2's EnqueueSetEvent's.
 * - A fence made SHARED opens on a second device through CreateSharedHandle's NT handle; that device's Wait, made on
 *   another thread before the first device signals, returns once it does, and its own Signal after it completes.
 * - On Metal (GPU-only waits), the second device's Wait for a value nothing gives yet returns at once on the same thread,
 *   its later Signal completing only after the first device's.
 * - Refusals: unknown flags, another device's fence, a handle of an unshared fence. */
#define INITGUID
#include <tezhip/d3d11.h>
#include <dlfcn.h>
#include <pthread.h>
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

static volatile int signaled[8];
static HRESULT signal_event(HANDLE event) {
    int k = (int)(intptr_t)event;
    if (k >= 1 && k < 8) __atomic_add_fetch(&signaled[k], 1, __ATOMIC_SEQ_CST);
    return S_OK;
}
static int seen(int k) { return __atomic_load_n(&signaled[k], __ATOMIC_SEQ_CST); }

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
/* Waits up to two seconds for event `k`. */
static int await_event(int k) {
    double until = now() + 2;
    while (!seen(k) && now() < until) {
        struct timespec pause = {0, 1000000};
        nanosleep(&pause, NULL);
    }
    return seen(k);
}

static ID3D11Device *make_device(ID3D11DeviceContext **context) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    return D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, context) == S_OK ? d : NULL;
}

/* Some GPU work: a 4 MiB buffer copied twice. */
static int copy_work(ID3D11Device *d, ID3D11DeviceContext *ctx) {
    D3D11_BUFFER_DESC bd = {.ByteWidth = 4 << 20, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    ID3D11Buffer *a = NULL, *b = NULL;
    if (d->lpVtbl->CreateBuffer(d, &bd, NULL, &a) != S_OK || d->lpVtbl->CreateBuffer(d, &bd, NULL, &b) != S_OK) return 1;
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)b, (ID3D11Resource *)a);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)a, (ID3D11Resource *)b);
    a->lpVtbl->Release(a);
    b->lpVtbl->Release(b);
    return 0;
}

struct waiter {
    ID3D11DeviceContext4 *context;
    ID3D11Fence *fence, *own;
    HRESULT wait, signal;
};
static void *wait_then_signal(void *arg) {
    struct waiter *w = arg;
    w->wait = w->context->lpVtbl->Wait(w->context, w->fence, 10);
    w->signal = w->context->lpVtbl->Signal(w->context, w->own, 1);
    return NULL;
}

int main(void) {
    ID3D11DeviceContext *ctx = NULL;
    ID3D11Device *d = make_device(&ctx);
    EXPECT(d);
    void (*set_signal)(HRESULT (*)(HANDLE)) = (void (*)(HRESULT (*)(HANDLE)))dlsym(RTLD_DEFAULT, "tezhip_dxgi_set_event_signal");
    EXPECT(set_signal);
    set_signal(signal_event);
    ID3D11Device5 *d5 = NULL;
    ID3D11DeviceContext4 *c4 = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D11Device5, (void **)&d5) == S_OK);
    EXPECT(ctx->lpVtbl->QueryInterface(ctx, &IID_ID3D11DeviceContext4, (void **)&c4) == S_OK);

    /* Creation and refusals. */
    ID3D11Fence *fence = NULL, *bad = NULL;
    EXPECT(d5->lpVtbl->CreateFence(d5, 3, (D3D11_FENCE_FLAG)0x10, &IID_ID3D11Fence, (void **)&bad) == E_INVALIDARG && !bad);
    EXPECT(d5->lpVtbl->CreateFence(d5, 3, D3D11_FENCE_FLAG_NONE, &IID_ID3D11Fence, (void **)&fence) == S_OK && fence);
    EXPECT(fence->lpVtbl->GetCompletedValue(fence) == 3);
    HANDLE handle = NULL;
    EXPECT(fence->lpVtbl->CreateSharedHandle(fence, NULL, 0x10000000, NULL, &handle) == E_INVALIDARG && !handle);

    /* A Signal after GPU work, seen through the value, an event, and a NULL event's wait. */
    EXPECT(copy_work(d, ctx) == 0);
    EXPECT(c4->lpVtbl->Signal(c4, fence, 4) == S_OK);
    EXPECT(fence->lpVtbl->SetEventOnCompletion(fence, 4, (HANDLE)1) == S_OK);
    EXPECT(await_event(1));
    EXPECT(fence->lpVtbl->GetCompletedValue(fence) == 4);
    /* An event before its Signal. */
    EXPECT(fence->lpVtbl->SetEventOnCompletion(fence, 6, (HANDLE)2) == S_OK);
    EXPECT(!seen(2));
    EXPECT(copy_work(d, ctx) == 0);
    EXPECT(c4->lpVtbl->Signal(c4, fence, 6) == S_OK);
    EXPECT(await_event(2) == 1);
    EXPECT(copy_work(d, ctx) == 0);
    EXPECT(c4->lpVtbl->Signal(c4, fence, 7) == S_OK);
    EXPECT(fence->lpVtbl->SetEventOnCompletion(fence, 7, NULL) == S_OK && fence->lpVtbl->GetCompletedValue(fence) >= 7);
    EXPECT(c4->lpVtbl->Wait(c4, fence, 7) == S_OK);

    /* Deferred contexts refuse fences; Flush1's event. */
    ID3D11DeviceContext *deferred = NULL;
    ID3D11DeviceContext4 *deferred4 = NULL;
    EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &deferred) == S_OK);
    EXPECT(deferred->lpVtbl->QueryInterface(deferred, &IID_ID3D11DeviceContext4, (void **)&deferred4) == S_OK);
    EXPECT(deferred4->lpVtbl->Signal(deferred4, fence, 9) == E_INVALIDARG && deferred4->lpVtbl->Wait(deferred4, fence, 9) == E_INVALIDARG);
    deferred4->lpVtbl->Release(deferred4);
    deferred->lpVtbl->Release(deferred);
    EXPECT(copy_work(d, ctx) == 0);
    c4->lpVtbl->Flush1(c4, D3D11_CONTEXT_TYPE_ALL, (HANDLE)3);
    EXPECT(await_event(3) == 1);
    /* IDXGIDevice2's EnqueueSetEvent, the same for work the program has not flushed. */
    IDXGIDevice2 *dxgi = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_IDXGIDevice2, (void **)&dxgi) == S_OK);
    EXPECT(copy_work(d, ctx) == 0);
    EXPECT(dxgi->lpVtbl->EnqueueSetEvent(dxgi, NULL) == E_INVALIDARG);
    EXPECT(dxgi->lpVtbl->EnqueueSetEvent(dxgi, (HANDLE)4) == S_OK);
    EXPECT(await_event(4) == 1);
    dxgi->lpVtbl->Release(dxgi);

    /* A shared fence on a second device, waited for on another thread before the first device signals. */
    ID3D11DeviceContext *ctx2 = NULL;
    ID3D11Device *other = make_device(&ctx2);
    EXPECT(other);
    ID3D11Device5 *o5 = NULL;
    ID3D11DeviceContext4 *oc4 = NULL;
    EXPECT(other->lpVtbl->QueryInterface(other, &IID_ID3D11Device5, (void **)&o5) == S_OK);
    EXPECT(ctx2->lpVtbl->QueryInterface(ctx2, &IID_ID3D11DeviceContext4, (void **)&oc4) == S_OK);
    EXPECT(oc4->lpVtbl->Signal(oc4, fence, 1) == E_INVALIDARG); /* another device's fence */
    ID3D11Fence *shared = NULL, *opened = NULL, *own = NULL;
    EXPECT(d5->lpVtbl->CreateFence(d5, 0, D3D11_FENCE_FLAG_SHARED, &IID_ID3D11Fence, (void **)&shared) == S_OK);
    EXPECT(shared->lpVtbl->CreateSharedHandle(shared, NULL, 0x10000000, NULL, &handle) == S_OK && handle);
    EXPECT(o5->lpVtbl->OpenSharedFence(o5, handle, &IID_ID3D11Fence, (void **)&opened) == S_OK && opened);
    EXPECT(o5->lpVtbl->CreateFence(o5, 0, D3D11_FENCE_FLAG_NONE, &IID_ID3D11Fence, (void **)&own) == S_OK);
    struct waiter w = {oc4, opened, own, E_FAIL, E_FAIL};
    pthread_t thread;
    EXPECT(pthread_create(&thread, NULL, wait_then_signal, &w) == 0);
    struct timespec pause = {0, 20000000};
    nanosleep(&pause, NULL);
    EXPECT(own->lpVtbl->GetCompletedValue(own) == 0);
    EXPECT(copy_work(d, ctx) == 0);
    EXPECT(c4->lpVtbl->Signal(c4, shared, 10) == S_OK);
    EXPECT(pthread_join(thread, NULL) == 0);
    EXPECT(w.wait == S_OK && w.signal == S_OK);
    EXPECT(own->lpVtbl->SetEventOnCompletion(own, 1, NULL) == S_OK);
    EXPECT(opened->lpVtbl->GetCompletedValue(opened) >= 10 && shared->lpVtbl->GetCompletedValue(shared) >= 10);

    /* On Metal, a Wait for a value nothing gives yet returns at once (the GPU waits): on one thread, the second device's
     * later Signal stays unset until the first device signals. */
    const char *target = getenv("TEZHIP_D3D11_TARGET");
    if (!target || !strcmp(target, "metal")) {
        EXPECT(oc4->lpVtbl->Wait(oc4, opened, 20) == S_OK);
        EXPECT(oc4->lpVtbl->Signal(oc4, own, 2) == S_OK);
        nanosleep(&pause, NULL);
        EXPECT(own->lpVtbl->GetCompletedValue(own) == 1);
        EXPECT(copy_work(d, ctx) == 0);
        EXPECT(c4->lpVtbl->Signal(c4, shared, 20) == S_OK);
        EXPECT(own->lpVtbl->SetEventOnCompletion(own, 2, NULL) == S_OK && opened->lpVtbl->GetCompletedValue(opened) >= 20);
    }

    own->lpVtbl->Release(own);
    opened->lpVtbl->Release(opened);
    shared->lpVtbl->Release(shared);
    oc4->lpVtbl->Release(oc4);
    o5->lpVtbl->Release(o5);
    ctx2->lpVtbl->Release(ctx2);
    EXPECT(other->lpVtbl->Release(other) == 0);
    fence->lpVtbl->Release(fence);
    c4->lpVtbl->Release(c4);
    d5->lpVtbl->Release(d5);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("fences: ok\n");
    return 0;
}
