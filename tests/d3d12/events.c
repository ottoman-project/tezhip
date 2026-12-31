/* Fence events: ID3D12Fence::SetEventOnCompletion with an event, which Tezhip
 * signals through the function the program registers (tezhip_d3d12_set_event_signal): at once
 * when the fence already has the value, before a CPU Signal returns (and an idle queue's), after a
 * queue's Signal once its GPU work completes (registered before and after that Signal), several
 * events for one value, Device1's events for any or all of several fences, and an event left
 * pending when the device goes, which must not hold the release. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    int signaled;
} Event;

static int signals;

static HRESULT signal_event(HANDLE handle) {
    Event *e = handle;
    pthread_mutex_lock(&e->lock);
    e->signaled += 1;
    __atomic_add_fetch(&signals, 1, __ATOMIC_RELAXED);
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

static int execute(ID3D12CommandQueue *q, ID3D12GraphicsCommandList *l) {
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    return 1;
}

int main(void) {
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &desc, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, desc.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, desc.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    Event events[8];
    for (int i = 0; i < 8; ++i) make(&events[i]);

    /* Without a signal function, only NULL events, but on Windows, where events are the system's. */
#ifndef _WIN32
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, &events[0]) == E_NOTIMPL);
#endif
    tezhip_d3d12_set_event_signal(signal_event);

    /* A value the fence has: signaled before the call returns. */
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 0, &events[0]) == S_OK && count(&events[0]) == 1);

    /* A CPU Signal. */
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 5, &events[1]) == S_OK);
    EXPECT(count(&events[1]) == 0);
    EXPECT(ID3D12Fence_Signal(f, 5) == S_OK);
    /* Set before Signal returns, as Direct3D sets it. */
    EXPECT(count(&events[1]) == 1 && ID3D12Fence_GetCompletedValue(f) == 5);

    /* A queue's Signal after GPU work, the event registered after it. */
    EXPECT(execute(q, l));
    EXPECT(ID3D12CommandQueue_Signal(q, f, 6) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 6, &events[2]) == S_OK);
    EXPECT(signaled_soon(&events[2]) && ID3D12Fence_GetCompletedValue(f) >= 6);

    /* Registered before the work and its Signal: the waiter finds the Signal once queued. */
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 7, &events[3]) == S_OK);
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK && ID3D12GraphicsCommandList_Reset(l, a, NULL) == S_OK &&
           ID3D12GraphicsCommandList_Close(l) == S_OK);
    EXPECT(execute(q, l));
    EXPECT(ID3D12CommandQueue_Signal(q, f, 7) == S_OK);
    EXPECT(signaled_soon(&events[3]) && ID3D12Fence_GetCompletedValue(f) >= 7);

    /* Two events for one value, and a later value passing an earlier one's. */
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 8, &events[4]) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 8, &events[5]) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 9, &events[6]) == S_OK);
    EXPECT(ID3D12Fence_Signal(f, 10) == S_OK);
    EXPECT(signaled_soon(&events[4]) && signaled_soon(&events[5]) && signaled_soon(&events[6]));
    EXPECT(count(&events[4]) == 1 && count(&events[5]) == 1 && count(&events[6]) == 1);

    /* A queue's Signal with nothing pending: the fence and its event at once. */
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 11, &events[0]) == S_OK);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 11) == S_OK);
    EXPECT(count(&events[0]) == 2 && ID3D12Fence_GetCompletedValue(f) == 11);

    /* Several fences (Device1): any of them, then all, each set by the Signal that completes it. */
    ID3D12Device1 *d1 = NULL;
    ID3D12Fence *h = NULL;
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device1, (void **)&d1) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&h) == S_OK);
    ID3D12Fence *pair[2] = {f, h};
    UINT64 any[2] = {20, 1}, all[2] = {21, 2};
    make(&events[1]);
    make(&events[2]);
    EXPECT(ID3D12Device1_SetEventOnMultipleFenceCompletion(d1, pair, any, 2, D3D12_MULTIPLE_FENCE_WAIT_FLAG_ANY, &events[1]) == S_OK);
    EXPECT(ID3D12Device1_SetEventOnMultipleFenceCompletion(d1, pair, all, 2, D3D12_MULTIPLE_FENCE_WAIT_FLAG_ALL, &events[2]) == S_OK);
    EXPECT(count(&events[1]) == 0 && count(&events[2]) == 0);
    EXPECT(ID3D12Fence_Signal(h, 1) == S_OK);
    EXPECT(count(&events[1]) == 1 && count(&events[2]) == 0);
    EXPECT(ID3D12Fence_Signal(f, 21) == S_OK && count(&events[2]) == 0);
    EXPECT(ID3D12Fence_Signal(h, 2) == S_OK && count(&events[2]) == 1 && count(&events[1]) == 1);
    ID3D12Fence_Release(h);
    ID3D12Device1_Release(d1);

    /* Left pending as the device goes: never signaled, and the release does not wait for it. */
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 100, &events[7]) == S_OK);
    ID3D12Fence_Release(f);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    EXPECT(count(&events[7]) == 0);
    EXPECT(__atomic_load_n(&signals, __ATOMIC_RELAXED) == 10);
    tezhip_d3d12_set_event_signal(NULL);
    printf("d3d12 events: ok\n");
    return 0;
}
