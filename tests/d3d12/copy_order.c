// Copies that overwrite what earlier copies of the same list read: the buffer just read, one of more buffers than host Vulkan's encoder
// remembers (tracked_writes), and a buffer handed down a chain. The bytes check the order; under the validation layer with synchronization
// validation (tests/linux.py --validate) a copy that does not wait for those reads is reported even when the bytes come out right.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

enum { BUFFERS = 12, WORDS = 1 << 16, BYTES = WORDS * 4 };

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 bytes, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = bytes, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    HRESULT made = ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return made == S_OK ? r : NULL;
}

static void move(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER barrier = {.Transition = {r, 0, from, to}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
}

int main(void) {
    const D3D12_RESOURCE_STATES reads = D3D12_RESOURCE_STATE_COPY_SOURCE, writes = D3D12_RESOURCE_STATE_COPY_DEST;
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    // The upload's part k holds k + 1 throughout.
    ID3D12Resource *upload = buffer(d, D3D12_HEAP_TYPE_UPLOAD, (UINT64)BYTES * (BUFFERS + 1), D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, (UINT64)BYTES * (2 * BUFFERS + 2), writes);
    ID3D12Resource *held[BUFFERS];
    EXPECT(upload && readback);
    for (int k = 0; k < BUFFERS; ++k) EXPECT((held[k] = buffer(d, D3D12_HEAP_TYPE_DEFAULT, BYTES, writes)));
    uint32_t *words = NULL;
    EXPECT(ID3D12Resource_Map(upload, 0, NULL, (void **)&words) == S_OK);
    for (uint32_t k = 0; k < WORDS * (BUFFERS + 1); ++k) words[k] = k / WORDS + 1;
    ID3D12Resource_Unmap(upload, 0, NULL);
    for (int k = 0; k < BUFFERS; ++k) {
        ID3D12GraphicsCommandList_CopyBufferRegion(l, held[k], 0, upload, (UINT64)BYTES * k, BYTES);
        move(l, held[k], writes, reads);
    }
    // Every buffer read, then the first overwritten: more than are remembered.
    for (int k = 0; k < BUFFERS; ++k) ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, (UINT64)BYTES * k, held[k], 0, BYTES);
    move(l, held[0], reads, writes);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, held[0], 0, upload, (UINT64)BYTES * BUFFERS, BYTES);
    move(l, held[0], writes, reads);
    // Each takes the next one's words just after its own were read: 2, 3, and so on; the last keeps its own.
    for (int k = 0; k < BUFFERS; ++k) {
        if (k) {
            move(l, held[k - 1], reads, writes);
            ID3D12GraphicsCommandList_CopyBufferRegion(l, held[k - 1], 0, held[k], 0, BYTES);
            move(l, held[k - 1], writes, reads);
        } else {
            ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, (UINT64)BYTES * 2 * BUFFERS, held[0], 0, BYTES);
        }
    }
    for (int k = 0; k < BUFFERS; ++k) ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, (UINT64)BYTES * (BUFFERS + k), held[k], 0, BYTES);
    // Overwrite the last buffer just read, then read its new contents. A run longer than one
    // native batch, with pairs of adjacent copies, gaps and repeated source ranges.
    ID3D12Resource *last = held[BUFFERS - 1];
    move(l, last, reads, writes);
    static uint32_t expected[WORDS];
    for (int k = 0; k < WORDS; k++) expected[k] = BUFFERS;
    for (UINT k = 0; k < 40; k++) {
        const UINT part = (k * 7) % BUFFERS;
        const UINT start = k * 512;
        for (UINT j = 0; j < 2; j++)
            ID3D12GraphicsCommandList_CopyBufferRegion(l, last, 4 * (start + 128 * j), upload, BYTES * part + 512 * j, 512);
        for (UINT j = 0; j < 256; j++) expected[start + j] = part + 1;
    }
    // A partial overwrite of the last joined pair, then a return to an earlier range.
    const UINT offsets[] = {39 * 512 + 192, 64, 64, 128};
    for (UINT k = 0; k < 4; ++k) {
        ID3D12GraphicsCommandList_CopyBufferRegion(l, last, 4 * offsets[k], upload, BYTES * (k + 3), 512);
        for (UINT j = 0; j < 128; j++) expected[offsets[k] + j] = k + 4;
    }
    move(l, last, writes, reads);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, (UINT64)BYTES * (2 * BUFFERS + 1), last, 0, BYTES);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&words) == S_OK);
    int bad = 0;
    for (int part = 0; part <= 2 * BUFFERS; ++part) {
        const uint32_t want = part == 2 * BUFFERS ? BUFFERS + 1 : part < BUFFERS ? (uint32_t)part + 1
                              : part == 2 * BUFFERS - 1 ? BUFFERS : (uint32_t)(part - BUFFERS) + 2;
        for (int k = 0; k < WORDS; ++k)
            if (words[part * WORDS + k] != want && bad++ < 4) fprintf(stderr, "part %d word %d: %u, not %u\n", part, k, words[part * WORDS + k], want);
    }
    EXPECT(!bad);
    EXPECT(!memcmp(words + WORDS * (2 * BUFFERS + 1), expected, sizeof expected));
    ID3D12Resource_Unmap(readback, 0, NULL);
    for (int k = 0; k < BUFFERS; ++k) ID3D12Resource_Release(held[k]);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(upload);
    ID3D12Fence_Release(f);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("copy order: %d parts\n", 2 * BUFFERS + 2);
    return 0;
}
