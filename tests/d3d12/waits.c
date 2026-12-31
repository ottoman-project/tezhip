/* Queue waits: ID3D12CommandQueue::Wait on a value nothing has queued yet. The
 * queue holds what follows (executions, Signals) until a CPU Signal or another queue's Signal
 * gives the value, while other queues run on. A held execution runs the packets its lists had
 * when executed, though the list is reset and recorded again before it runs, and it reads data
 * written after the Wait. A queue released while holding work still runs it. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdint.h>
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

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type, .CreationNodeMask = 1, .VisibleNodeMask = 1};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER,
                                .Width = 64,
                                .Height = 1,
                                .DepthOrArraySize = 1,
                                .MipLevels = 1,
                                .SampleDesc = {1, 0},
                                .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL,
                                             &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static uint32_t *map(ID3D12Resource *r) {
    void *p = NULL;
    D3D12_RANGE none = {0, 0};
    if (ID3D12Resource_Map(r, 0, &none, &p) != S_OK) return NULL;
    return p;
}

/* Records a copy of words [first, first + count) of `from` into `to`. */
static int record(ID3D12GraphicsCommandList *l, ID3D12CommandAllocator *a, ID3D12Resource *to, ID3D12Resource *from,
                  UINT first, UINT count) {
    if (ID3D12GraphicsCommandList_Reset(l, a, NULL) != S_OK) return 0;
    ID3D12GraphicsCommandList_CopyBufferRegion(l, to, 4 * first, from, 4 * first, 4 * count);
    return ID3D12GraphicsCommandList_Close(l) == S_OK;
}

static void execute(ID3D12CommandQueue *q, ID3D12GraphicsCommandList *l) {
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
}

/* Blocks until `f` has `value` (a NULL event waits). */
static int reach(ID3D12Fence *f, UINT64 value) { return ID3D12Fence_SetEventOnCompletion(f, value, NULL) == S_OK; }

/* Whether `f` stays below `value` for 50 ms. */
static int stays_below(ID3D12Fence *f, UINT64 value) {
    for (int i = 0; i < 10; ++i) {
        if (ID3D12Fence_GetCompletedValue(f) >= value) return 0;
        struct timespec pause = {0, 5000000};
        nanosleep(&pause, NULL);
    }
    return 1;
}

int main(void) {
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL, *other = NULL;
    ID3D12CommandAllocator *a = NULL, *b = NULL;
    ID3D12GraphicsCommandList *l = NULL, *m = NULL;
    ID3D12Fence *f = NULL, *done = NULL, *others = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &desc, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandQueue(d, &desc, &IID_ID3D12CommandQueue, (void **)&other) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, desc.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, desc.Type, &IID_ID3D12CommandAllocator, (void **)&b) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, desc.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, desc.Type, b, NULL, &IID_ID3D12GraphicsCommandList, (void **)&m) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Close(m) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&done) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&others) == S_OK);
    ID3D12Resource *upload = buffer(d, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *side = buffer(d, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(upload && readback && side);
    uint32_t *source = map(upload), *result = map(readback), *side_result = map(side);
    EXPECT(source && result && side_result);
    for (int i = 0; i < 16; ++i) source[i] = 100 + i;

    /* A Wait for a value only the CPU will give: the execution and Signal after it are held. */
    EXPECT(ID3D12CommandQueue_Wait(q, f, 1) == S_OK);
    EXPECT(record(l, a, readback, upload, 0, 4));
    execute(q, l);
    EXPECT(ID3D12CommandQueue_Signal(q, done, 1) == S_OK);
    /* Another queue runs on meanwhile. */
    EXPECT(record(m, b, side, upload, 0, 16));
    execute(other, m);
    EXPECT(ID3D12CommandQueue_Signal(other, others, 1) == S_OK && reach(others, 1));
    EXPECT(side_result[15] == 115);
    EXPECT(stays_below(done, 1) && result[0] == 0);
    /* The list recorded again: the held execution keeps the packets it had. Data written after the
     * Wait is what it copies. */
    EXPECT(record(l, a, readback, upload, 8, 4));
    source[0] = 7;
    EXPECT(ID3D12Fence_Signal(f, 1) == S_OK && reach(done, 1));
    EXPECT(result[0] == 7 && result[3] == 103 && result[8] == 0);

    /* A Wait another queue's Signal satisfies; Signal and Wait of one value on one queue. */
    EXPECT(ID3D12CommandQueue_Wait(q, f, 2) == S_OK);
    execute(q, l);
    EXPECT(ID3D12CommandQueue_Signal(q, done, 2) == S_OK);
    EXPECT(stays_below(done, 2) && result[8] == 0);
    EXPECT(ID3D12CommandQueue_Signal(other, f, 2) == S_OK && reach(done, 2));
    EXPECT(result[8] == 108 && result[11] == 111);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 3) == S_OK && ID3D12CommandQueue_Wait(q, f, 3) == S_OK);
    EXPECT(ID3D12CommandQueue_Signal(q, done, 3) == S_OK && reach(done, 3));

    /* A queue released while holding work still runs it. */
    memset(result, 0, 64);
    EXPECT(record(l, a, readback, upload, 12, 4));
    EXPECT(ID3D12CommandQueue_Wait(q, f, 4) == S_OK);
    execute(q, l);
    EXPECT(ID3D12CommandQueue_Signal(q, done, 4) == S_OK);
    ID3D12CommandQueue_Release(q);
    EXPECT(stays_below(done, 4));
    EXPECT(ID3D12Fence_Signal(f, 4) == S_OK && reach(done, 4));
    EXPECT(result[12] == 112 && result[0] == 0);

    /* A device going with work held behind a Wait nothing will satisfy. */
    EXPECT(ID3D12Device_CreateCommandQueue(d, &desc, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12CommandQueue_Wait(q, f, 100) == S_OK);
    execute(q, l);
    ID3D12CommandQueue_Release(q);

    ID3D12Resource_Release(side);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(upload);
    ID3D12Fence_Release(others);
    ID3D12Fence_Release(done);
    ID3D12Fence_Release(f);
    ID3D12GraphicsCommandList_Release(m);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(b);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(other);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("d3d12 waits: ok\n");
    return 0;
}
