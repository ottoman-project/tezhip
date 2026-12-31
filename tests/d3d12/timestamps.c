// Timestamps as a frame's profiler takes them: a heap whose queries every frame writes again, copies
// between them, and ResolveQueryData right after the last, twice (the first query alone, then the others), into the frame's
// own part of a readback buffer. Up to two frames are in flight. Every value is the frame's own: past the frame's before it, in
// order, and none zero (a sample not yet there) nor the frame before's (the query's old one). The first query is written once
// more after its resolve, which does not change what was resolved.
// Then the same with a shared fence, whose value the GPU gives, and with the results copied by the GPU: resolved into a
// default heap's buffer, then copied into the readback one.
// Argument: the frames, 300 without one; a fifth of them for the last.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdio.h>
#include <stdlib.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

enum { QUERIES = 6, FLIGHT = 2, BYTES = 1 << 20 };

static ID3D12Resource *buffer(ID3D12Device *device, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, uint64_t bytes) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = bytes, .Height = 1, .DepthOrArraySize = 1,
        .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *made = NULL;
    ID3D12Device_CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&made);
    return made;
}

static int run(int frames, int shared, int copied) {
    ID3D12Device *device = NULL;
    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&device) == S_OK);
    ID3D12CommandQueue *queue = NULL;
    D3D12_COMMAND_QUEUE_DESC queue_desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue) == S_OK);
    ID3D12QueryHeap *heap = NULL;
    D3D12_QUERY_HEAP_DESC heap_desc = {.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP, .Count = QUERIES};
    EXPECT(ID3D12Device_CreateQueryHeap(device, &heap_desc, &IID_ID3D12QueryHeap, (void **)&heap) == S_OK);
    ID3D12Resource *from = buffer(device, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_SOURCE, BYTES);
    ID3D12Resource *to = buffer(device, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, BYTES);
    ID3D12Resource *readback = buffer(device, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, 8 * QUERIES * FLIGHT);
    ID3D12Resource *middle = buffer(device, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, 8 * QUERIES);
    ID3D12Fence *fence = NULL;
    EXPECT(from && to && readback && middle && ID3D12Device_CreateFence(device, 0, shared ? D3D12_FENCE_FLAG_SHARED : D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence) == S_OK);
    ID3D12CommandAllocator *allocators[FLIGHT] = {0};
    ID3D12GraphicsCommandList *list = NULL;
    for (int k = 0; k < FLIGHT; k++)
        EXPECT(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocators[k]) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0], NULL, &IID_ID3D12GraphicsCommandList, (void **)&list) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Close(list) == S_OK);
    const uint64_t *values = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&values) == S_OK);
    uint64_t last = 0;
    int zero = 0, old = 0, disordered = 0;
    for (int f = 0; f < frames + FLIGHT; f++) {
        const int slot = f % FLIGHT;
        if (f >= FLIGHT) {    // the frame FLIGHT before
            const uint64_t done = (uint64_t)(f - FLIGHT + 1);
            if (ID3D12Fence_GetCompletedValue(fence) < done) EXPECT(ID3D12Fence_SetEventOnCompletion(fence, done, NULL) == S_OK);
            const uint64_t *got = values + slot * QUERIES, before = last;
            for (int q = 0; q < QUERIES; q++) {
                if (got[q] == 0) zero++;
                else if (got[q] <= before) old++;
                else if (got[q] < last) disordered++;
                if (got[q] > last) last = got[q];
            }
        }
        if (f >= frames) continue;
        EXPECT(ID3D12CommandAllocator_Reset(allocators[slot]) == S_OK);
        EXPECT(ID3D12GraphicsCommandList_Reset(list, allocators[slot], NULL) == S_OK);
        for (uint32_t q = 0; q < QUERIES; q++) {
            if (q != 0 && q != 3) ID3D12GraphicsCommandList_CopyBufferRegion(list, to, 0, from, 0, BYTES);    // 2 and 3 have nothing between
            ID3D12GraphicsCommandList_EndQuery(list, heap, D3D12_QUERY_TYPE_TIMESTAMP, q);
        }
        const uint64_t at = 8 * (uint64_t)(slot * QUERIES);
        ID3D12GraphicsCommandList_ResolveQueryData(list, heap, D3D12_QUERY_TYPE_TIMESTAMP, 0, 1, copied ? middle : readback, copied ? 0 : at);
        ID3D12GraphicsCommandList_ResolveQueryData(list, heap, D3D12_QUERY_TYPE_TIMESTAMP, 1, QUERIES - 1, copied ? middle : readback, copied ? 8 : at + 8);
        ID3D12GraphicsCommandList_EndQuery(list, heap, D3D12_QUERY_TYPE_TIMESTAMP, 0);
        if (copied) {
            D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION, .Transition = {middle,
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE}};
            ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
            ID3D12GraphicsCommandList_CopyBufferRegion(list, readback, at, middle, 0, 8 * QUERIES);
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
        }
        EXPECT(ID3D12GraphicsCommandList_Close(list) == S_OK);
        ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList *const *)&list);
        EXPECT(ID3D12CommandQueue_Signal(queue, fence, (uint64_t)f + 1) == S_OK);
    }
    if (zero || old || disordered)
        fprintf(stderr, "shared %d, copied %d: of %d timestamps, %d zero, %d of an earlier frame, %d out of order\n", shared, copied, frames * QUERIES, zero, old, disordered);
    EXPECT(zero == 0 && old == 0 && disordered == 0);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(device) == S_OK);
    ID3D12Resource_Unmap(readback, 0, NULL);
    ID3D12GraphicsCommandList_Release(list);
    for (int k = 0; k < FLIGHT; k++) ID3D12CommandAllocator_Release(allocators[k]);
    ID3D12Fence_Release(fence);
    ID3D12Resource_Release(readback); ID3D12Resource_Release(middle); ID3D12Resource_Release(to); ID3D12Resource_Release(from);
    ID3D12QueryHeap_Release(heap); ID3D12CommandQueue_Release(queue); ID3D12Device_Release(device);
    return 0;
}

int main(int argc, char **argv) {
    const int frames = argc > 1 ? atoi(argv[1]) : 300;
    const int plain = run(frames, 0, 0), shared = run(frames, 1, 0), copied = run(frames / 5, 0, 1);
    return plain || shared || copied;
}
