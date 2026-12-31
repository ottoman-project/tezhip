/* Shared fences: D3D12 fences made with D3D12_FENCE_FLAG_SHARED, opened on a second D3D12
 * device and on a D3D11 device through NT handles, and D3D11's shared fences opened on D3D12; both targets.
 * - CPU Signals and queue Signals after GPU work reach the other devices' fence objects.
 * - A queue's Wait for another device's value: met by a queued Signal, and held until a later one (the second device's
 *   own Signal and fence event behind it stay unset until then).
 * - D3D11 waits for D3D12's queue Signal (on the GPU on Metal), and D3D12 for D3D11's, with a fence event.
 * - On Metal (GPU-only waits), D3D11's Wait for a value nothing gives yet returns at once, and the same thread's CPU
 *   Signal through D3D12 releases the D3D11 work after it.
 * - Work a shared fence says is done is done: at once, its list runs again and its allocator is reset, though the GPU gives
 *   the fence its value before the submission's completion is seen. An allocator still in use is refused.
 * - Names (CreateSharedHandle's and OpenSharedHandleByName), a device released with a Signal still queued (its value
 *   reaches the other devices), and the refusals: an unshared fence's handle, a non-fence object. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <errno.h>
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

void *d11_create(void);
unsigned long d11_release(void *device);
void *d11_open(void *device, void *handle);
void *d11_fence(void *device, int shared, void **handle);
void d11_fence_release(void *fence);
unsigned long long d11_value(void *fence);
int d11_await(void *fence, unsigned long long value);
int d11_signal(void *device, void *fence, unsigned long long value);
int d11_wait(void *device, void *fence, unsigned long long value);
int d11_signal_long(void *device, void *fence, unsigned long long value);

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    int signaled;
} Event;

static HRESULT signal_event(HANDLE handle) {
    Event *e = handle;
    pthread_mutex_lock(&e->lock);
    e->signaled += 1;
    pthread_cond_broadcast(&e->changed);
    pthread_mutex_unlock(&e->lock);
    return S_OK;
}
static void make(Event *e) {
    pthread_mutex_init(&e->lock, NULL);
    pthread_cond_init(&e->changed, NULL);
    e->signaled = 0;
}
static int count(Event *e) {
    pthread_mutex_lock(&e->lock);
    int n = e->signaled;
    pthread_mutex_unlock(&e->lock);
    return n;
}
/* Whether `e` is signaled within five seconds. */
static int signaled_soon(Event *e) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 5;
    pthread_mutex_lock(&e->lock);
    int result = 0;
    while (!e->signaled && result != ETIMEDOUT) result = pthread_cond_timedwait(&e->changed, &e->lock, &until);
    int n = e->signaled;
    pthread_mutex_unlock(&e->lock);
    return n != 0;
}
static void pause_ms(int ms) {
    struct timespec t = {0, ms * 1000000L};
    nanosleep(&t, NULL);
}

typedef struct {
    ID3D12Device *device;
    ID3D12CommandQueue *queue;
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList *list;
    ID3D12Resource *a, *b;
} D12;

static ID3D12Resource *buffer(ID3D12Device *d) {
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT, .CreationNodeMask = 1, .VisibleNodeMask = 1};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER,
                                .Width = 4 << 20,
                                .Height = 1,
                                .DepthOrArraySize = 1,
                                .MipLevels = 1,
                                .SampleDesc = {1, 0},
                                .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, NULL,
                                             &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

/* A device, its direct queue, and a list copying 4 MiB twice. */
static int open_device(D12 *s) {
    memset(s, 0, sizeof(*s));
    if (D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&s->device) != S_OK) return 0;
    D3D12_COMMAND_QUEUE_DESC desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    if (ID3D12Device_CreateCommandQueue(s->device, &desc, &IID_ID3D12CommandQueue, (void **)&s->queue) != S_OK ||
        ID3D12Device_CreateCommandAllocator(s->device, desc.Type, &IID_ID3D12CommandAllocator, (void **)&s->allocator) != S_OK ||
        ID3D12Device_CreateCommandList(s->device, 0, desc.Type, s->allocator, NULL, &IID_ID3D12GraphicsCommandList,
                                       (void **)&s->list) != S_OK)
        return 0;
    s->a = buffer(s->device);
    s->b = buffer(s->device);
    if (!s->a || !s->b) return 0;
    ID3D12GraphicsCommandList_CopyBufferRegion(s->list, s->b, 0, s->a, 0, 4 << 20);
    ID3D12GraphicsCommandList_CopyBufferRegion(s->list, s->a, 0, s->b, 0, 4 << 20);
    return ID3D12GraphicsCommandList_Close(s->list) == S_OK;
}
static void work(D12 *s) {
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)s->list};
    ID3D12CommandQueue_ExecuteCommandLists(s->queue, 1, lists);
}
static ID3D12Fence *fence(D12 *s, UINT64 initial, D3D12_FENCE_FLAGS flags) {
    ID3D12Fence *f = NULL;
    return ID3D12Device_CreateFence(s->device, initial, flags, &IID_ID3D12Fence, (void **)&f) == S_OK ? f : NULL;
}
static ID3D12Fence *open_fence(D12 *s, HANDLE handle) {
    ID3D12Fence *f = NULL;
    return ID3D12Device_OpenSharedHandle(s->device, handle, &IID_ID3D12Fence, (void **)&f) == S_OK ? f : NULL;
}
static ULONG close_device(D12 *s) {
    ID3D12Resource_Release(s->a);
    ID3D12Resource_Release(s->b);
    ID3D12GraphicsCommandList_Release(s->list);
    ID3D12CommandAllocator_Release(s->allocator);
    ID3D12CommandQueue_Release(s->queue);
    return ID3D12Device_Release(s->device);
}

static HRESULT record(D12 *s, int copies) {
    HRESULT status = ID3D12CommandAllocator_Reset(s->allocator);
    if (status != S_OK) return status;
    if ((status = ID3D12GraphicsCommandList_Reset(s->list, s->allocator, NULL)) != S_OK) return status;
    for (int k = 0; k < copies; ++k) ID3D12GraphicsCommandList_CopyBufferRegion(s->list, s->b, 0, s->a, 0, 4 << 20);
    return ID3D12GraphicsCommandList_Close(s->list);
}
/* Runs the list and spins until `f` says it is done. */
static int run(D12 *s, ID3D12Fence *f, UINT64 value) {
    work(s);
    if (ID3D12CommandQueue_Signal(s->queue, f, value) != S_OK) return 0;
    while (ID3D12Fence_GetCompletedValue(f) < value) {}
    return 1;
}

int main(void) {
    tezhip_d3d12_set_event_signal(signal_event);
    D12 one, two;
    EXPECT(open_device(&one) && open_device(&two));
    Event events[4];
    for (int i = 0; i < 4; ++i) make(&events[i]);

    /* Refusals. */
    ID3D12Fence *plain = fence(&one, 0, D3D12_FENCE_FLAG_NONE);
    HANDLE handle = NULL;
    EXPECT(plain && ID3D12Device_CreateSharedHandle(one.device, (ID3D12DeviceChild *)plain, NULL, 0x10000000, NULL, &handle) ==
                        E_INVALIDARG);
    EXPECT(ID3D12Device_CreateSharedHandle(one.device, (ID3D12DeviceChild *)one.allocator, NULL, 0x10000000, NULL, &handle) ==
           E_NOTIMPL);
    ID3D12Fence_Release(plain);

    /* A shared fence on the second device. */
    ID3D12Fence *f1 = fence(&one, 1, D3D12_FENCE_FLAG_SHARED);
    EXPECT(f1 && ID3D12Fence_GetCompletedValue(f1) == 1);
    EXPECT(ID3D12Device_CreateSharedHandle(one.device, (ID3D12DeviceChild *)f1, NULL, 0x10000000, NULL, &handle) == S_OK && handle);
    ID3D12Fence *f2 = open_fence(&two, handle);
    EXPECT(f2 && ID3D12Fence_GetCompletedValue(f2) == 1);
    EXPECT(ID3D12Fence_Signal(f1, 5) == S_OK && ID3D12Fence_GetCompletedValue(f2) == 5);

    /* A Wait a queued Signal meets. */
    ID3D12Fence *own2 = fence(&two, 0, D3D12_FENCE_FLAG_NONE);
    work(&one);
    EXPECT(ID3D12CommandQueue_Signal(one.queue, f1, 6) == S_OK);
    EXPECT(ID3D12CommandQueue_Wait(two.queue, f2, 6) == S_OK);
    work(&two);
    EXPECT(ID3D12CommandQueue_Signal(two.queue, own2, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(own2, 1, NULL) == S_OK && ID3D12Fence_GetCompletedValue(f2) >= 6);

    /* A Wait held until a later Signal: the second device's Signal and its event behind it. */
    EXPECT(ID3D12CommandQueue_Wait(two.queue, f2, 8) == S_OK);
    EXPECT(ID3D12CommandQueue_Signal(two.queue, own2, 2) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(own2, 2, &events[0]) == S_OK);
    pause_ms(30);
    EXPECT(ID3D12Fence_GetCompletedValue(own2) == 1 && count(&events[0]) == 0);
    EXPECT(ID3D12Fence_Signal(f1, 8) == S_OK);
    EXPECT(signaled_soon(&events[0]) && ID3D12Fence_GetCompletedValue(own2) == 2);

    /* D3D11 waits for a D3D12 queue's Signal. */
    void *d11 = d11_create();
    EXPECT(d11);
    void *f11 = d11_open(d11, handle);
    void *own11 = d11_fence(d11, 0, NULL);
    EXPECT(f11 && own11 && d11_value(f11) == 8);
    work(&one);
    EXPECT(ID3D12CommandQueue_Signal(one.queue, f1, 10) == S_OK);
    EXPECT(d11_wait(d11, f11, 10) && d11_signal(d11, own11, 1));
    EXPECT(d11_await(own11, 1) && d11_value(f11) >= 10);

    /* D3D12 waits for D3D11's Signal, with an event on the shared fence. */
    EXPECT(ID3D12Fence_SetEventOnCompletion(f1, 12, &events[1]) == S_OK);
    ID3D12Fence *own1 = fence(&one, 0, D3D12_FENCE_FLAG_NONE);
    HRESULT waited = ID3D12CommandQueue_Wait(one.queue, f1, 12);
    if (waited != S_OK) fprintf(stderr, "Wait: %#x (reason %#x)\n", (unsigned)waited, (unsigned)ID3D12Device_GetDeviceRemovedReason(one.device));
    EXPECT(waited == S_OK);
    EXPECT(ID3D12CommandQueue_Signal(one.queue, own1, 1) == S_OK);
    pause_ms(20);
    EXPECT(ID3D12Fence_GetCompletedValue(own1) == 0 && count(&events[1]) == 0);
    /* Long work before D3D11's Signal: D3D12's Signal after its Wait completes only after it (on Metal the held Wait
     * becomes a GPU wait once the Signal is submitted). */
    EXPECT(d11_signal_long(d11, f11, 12));
    EXPECT(ID3D12Fence_SetEventOnCompletion(own1, 1, NULL) == S_OK);
    EXPECT(ID3D12Fence_GetCompletedValue(f1) >= 12);
    EXPECT(signaled_soon(&events[1]) && ID3D12Fence_GetCompletedValue(f2) >= 12);

    /* On Metal (GPU-only waits), D3D11's Wait for a value nothing gives yet returns at once, and the same thread's CPU
     * Signal through D3D12 then releases D3D11's later work. */
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    if (!target || !strcmp(target, "metal")) {
        EXPECT(d11_wait(d11, f11, 30) && d11_signal(d11, own11, 5));
        pause_ms(30);
        EXPECT(d11_value(own11) == 1);
        EXPECT(ID3D12Fence_Signal(f1, 30) == S_OK);
        EXPECT(d11_await(own11, 5));
    }

    /* D3D11's shared fence, opened on D3D12. */
    HANDLE handle11 = NULL;
    void *g11 = d11_fence(d11, 1, &handle11);
    EXPECT(g11 && handle11);
    ID3D12Fence *g12 = open_fence(&two, handle11);
    EXPECT(g12 && d11_signal(d11, g11, 3));
    EXPECT(ID3D12Fence_SetEventOnCompletion(g12, 3, NULL) == S_OK && ID3D12Fence_GetCompletedValue(g12) == 3);
    EXPECT(ID3D12Fence_Signal(g12, 4) == S_OK && d11_value(g11) == 4);

    HANDLE named = NULL, opened = NULL;
    const WCHAR *name = (const WCHAR *)u"tezhip-shared-fence";
    EXPECT(ID3D12Device_CreateSharedHandle(one.device, (ID3D12DeviceChild *)f1, NULL, 0x10000000, name, &named) == S_OK);
    EXPECT(ID3D12Device_OpenSharedHandleByName(two.device, name, 0x10000000, &opened) == S_OK && opened);
    ID3D12Fence *f3 = open_fence(&two, opened);
    EXPECT(f3 && ID3D12Fence_GetCompletedValue(f3) == ID3D12Fence_GetCompletedValue(f1));

    /* Lists run again, and allocators reset, as soon as a shared fence says their work is done. */
    ID3D12Fence *turn = fence(&one, 0, D3D12_FENCE_FLAG_SHARED);
    UINT64 value = 0;
    EXPECT(turn && record(&one, 1) == S_OK);
    for (int k = 0; k < 300; ++k) {
        EXPECT(run(&one, turn, ++value));
        EXPECT(ID3D12Device_GetDeviceRemovedReason(one.device) == S_OK);
    }
    for (int k = 0; k < 300; ++k) {
        EXPECT(record(&one, 1) == S_OK);
        EXPECT(run(&one, turn, ++value));
    }
    EXPECT(record(&one, 400) == S_OK);
    work(&one);
    EXPECT(ID3D12CommandQueue_Signal(one.queue, turn, ++value) == S_OK);
    EXPECT(ID3D12CommandAllocator_Reset(one.allocator) == E_FAIL);
    EXPECT(ID3D12Fence_SetEventOnCompletion(turn, value, NULL) == S_OK && record(&one, 1) == S_OK);
    ID3D12Fence_Release(turn);

    /* The first device goes with a Signal queued: its value reaches the others. */
    work(&one);
    EXPECT(ID3D12CommandQueue_Signal(one.queue, f1, 40) == S_OK);
    ID3D12Fence_Release(own1);
    ID3D12Fence_Release(f1);
    EXPECT(close_device(&one) == 0);
    EXPECT(ID3D12Fence_GetCompletedValue(f2) == 40 && d11_value(f11) == 40);

    ID3D12Fence_Release(f3);
    ID3D12Fence_Release(g12);
    d11_fence_release(g11);
    d11_fence_release(own11);
    d11_fence_release(f11);
    EXPECT(d11_release(d11) == 0);
    ID3D12Fence_Release(own2);
    ID3D12Fence_Release(f2);
    EXPECT(close_device(&two) == 0);
    printf("shared fences: ok\n");
    return 0;
}
