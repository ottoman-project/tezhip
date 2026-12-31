// Memory heaps and placed resources: buffers placed in an upload heap and a
// default heap, and a texture in a texture heap, copied between and read back; placed buffers'
// addresses and mappings at their offsets; aliasing buffers seeing each other's bytes; a heap
// released while its resources live taking another; Direct3D's refusals (heap tier 1, offsets,
// categories) and GetResourceAllocationInfo's answers.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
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

enum { KB64 = 65536 };

static ID3D12Heap *heap(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 size, D3D12_HEAP_FLAGS flags, HRESULT *hr) {
    D3D12_HEAP_DESC desc = {.SizeInBytes = size, .Properties = {.Type = type}, .Flags = flags};
    ID3D12Heap *h = NULL;
    *hr = ID3D12Device_CreateHeap(d, &desc, &IID_ID3D12Heap, (void **)&h);
    return h;
}

static D3D12_RESOURCE_DESC buffer_desc(UINT64 width) {
    return (D3D12_RESOURCE_DESC){.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = width, .Height = 1, .DepthOrArraySize = 1,
                                 .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
}

static ID3D12Resource *placed(ID3D12Device *d, ID3D12Heap *h, UINT64 offset, const D3D12_RESOURCE_DESC *desc,
                              D3D12_RESOURCE_STATES state, HRESULT *hr) {
    ID3D12Resource *r = NULL;
    *hr = ID3D12Device_CreatePlacedResource(d, h, offset, desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return r;
}

int main(void) {
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    HRESULT hr;

    // Heap tier 1: a heap of every category, a zero size, and a 4 KiB alignment are refused.
    D3D12_FEATURE_DATA_D3D12_OPTIONS options;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof options) == S_OK);
    EXPECT(options.ResourceHeapTier == D3D12_RESOURCE_HEAP_TIER_1);
    EXPECT(!heap(d, D3D12_HEAP_TYPE_DEFAULT, KB64, D3D12_HEAP_FLAG_ALLOW_ALL_BUFFERS_AND_TEXTURES, &hr) && hr == E_INVALIDARG);
    EXPECT(!heap(d, D3D12_HEAP_TYPE_DEFAULT, 0, D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS, &hr) && hr == E_INVALIDARG);
    D3D12_HEAP_DESC small = {.SizeInBytes = KB64, .Properties = {.Type = D3D12_HEAP_TYPE_DEFAULT}, .Alignment = 4096,
                             .Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS};
    ID3D12Heap *refused = NULL;
    EXPECT(ID3D12Device_CreateHeap(d, &small, &IID_ID3D12Heap, (void **)&refused) == E_INVALIDARG && !refused);

    ID3D12Heap *upload = heap(d, D3D12_HEAP_TYPE_UPLOAD, 2 * KB64, D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS, &hr);
    EXPECT(upload && hr == S_OK);
    D3D12_HEAP_DESC got = ID3D12Heap_GetDesc(upload);
    EXPECT(got.SizeInBytes == 2 * KB64 && got.Alignment == KB64 && got.Flags == D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS);
    ID3D12Heap *gpu = heap(d, D3D12_HEAP_TYPE_DEFAULT, KB64, D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS, &hr);
    ID3D12Heap *textures = heap(d, D3D12_HEAP_TYPE_DEFAULT, 2 * KB64, D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES, &hr);
    EXPECT(gpu && textures);

    // Two upload buffers, one per 64 KiB, and an alias of the second.
    D3D12_RESOURCE_DESC bd = buffer_desc(256);
    ID3D12Resource *first = placed(d, upload, 0, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, &hr);
    ID3D12Resource *second = placed(d, upload, KB64, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, &hr);
    ID3D12Resource *alias = placed(d, upload, KB64, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, &hr);
    EXPECT(first && second && alias);
    EXPECT(ID3D12Resource_GetGPUVirtualAddress(first) && ID3D12Resource_GetGPUVirtualAddress(second) &&
           ID3D12Resource_GetGPUVirtualAddress(first) != ID3D12Resource_GetGPUVirtualAddress(second));
    // Refusals: an offset off 64 KiB, one past the heap, a buffer in a texture heap.
    EXPECT(!placed(d, upload, 256, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, &hr) && hr == E_INVALIDARG);
    EXPECT(!placed(d, upload, 2 * KB64, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, &hr) && hr == E_INVALIDARG);
    EXPECT(!placed(d, textures, 0, &bd, D3D12_RESOURCE_STATE_COMMON, &hr) && hr == E_INVALIDARG);

    uint32_t *words = NULL, *other = NULL;
    EXPECT(ID3D12Resource_Map(first, 0, NULL, (void **)&words) == S_OK);
    for (unsigned i = 0; i < 64; ++i) words[i] = 0x01000000u * (i % 255) + i;
    ID3D12Resource_Unmap(first, 0, NULL);
    EXPECT(ID3D12Resource_Map(second, 0, NULL, (void **)&words) == S_OK);
    EXPECT(ID3D12Resource_Map(alias, 0, NULL, (void **)&other) == S_OK);
    words[3] = 0xfeedface;
    EXPECT(other[3] == 0xfeedface && words != (uint32_t *)NULL);
    ID3D12Resource_Unmap(alias, 0, NULL);
    ID3D12Resource_Unmap(second, 0, NULL);

    // A default buffer and a 16 x 16 RGBA8 texture, placed.
    ID3D12Resource *target = placed(d, gpu, 0, &bd, D3D12_RESOURCE_STATE_COPY_DEST, &hr);
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 16, .Height = 16, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}};
    ID3D12Resource *texture = placed(d, textures, KB64, &td, D3D12_RESOURCE_STATE_COPY_DEST, &hr);
    EXPECT(target && texture);
    // A texture with render targets is refused in this heap.
    D3D12_RESOURCE_DESC rd = td;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    EXPECT(!placed(d, textures, 0, &rd, D3D12_RESOURCE_STATE_COMMON, &hr) && hr == E_INVALIDARG);

    // A heap released while its resources live takes another.
    EXPECT(ID3D12Heap_Release(gpu) == 0);
    ID3D12Resource *late = placed(d, gpu, 0, &bd, D3D12_RESOURCE_STATE_COMMON, &hr);
    EXPECT(late && hr == S_OK);
    ID3D12Resource_Release(late);

    // GetResourceAllocationInfo: buffers at 64 KiB; a 4 KiB alignment refused for buffers.
    D3D12_RESOURCE_ALLOCATION_INFO info = ID3D12Device_GetResourceAllocationInfo(d, 0, 1, &bd);
    EXPECT(info.SizeInBytes == KB64 && info.Alignment == KB64);
    D3D12_RESOURCE_DESC odd = bd;
    odd.Alignment = 4096;
    info = ID3D12Device_GetResourceAllocationInfo(d, 0, 1, &odd);
    EXPECT(info.SizeInBytes == ~(UINT64)0 && info.Alignment == KB64);
    info = ID3D12Device_GetResourceAllocationInfo(d, 0, 0, &bd);
    EXPECT(info.SizeInBytes == 0);
    D3D12_RESOURCE_DESC two[2] = {bd, td};
    info = ID3D12Device_GetResourceAllocationInfo(d, 0, 2, two);
    EXPECT(info.SizeInBytes >= 2 * KB64 && info.SizeInBytes % info.Alignment == 0 && info.Alignment >= KB64);

    // The copies: upload buffer to default buffer, and its first 16 words into the texture's first
    // row; both back.
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    D3D12_HEAP_PROPERTIES readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC rbd = buffer_desc(2048);
    ID3D12Resource *readback = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &rbd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&readback) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, target, 0, first, 0, 256);
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {.Offset = 0, .Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, 16, 1, 1, 256}};
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = texture, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = first, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = fp};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    D3D12_RESOURCE_BARRIER barriers[2] = {
        {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
         .Transition = {target, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE}},
        {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
         .Transition = {texture, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE}}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 2, barriers);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, target, 0, 256);
    // The second upload buffer, at 64 KiB, which its alias wrote: placed at its offset, apart from
    // the first.
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 1536, second, 0, 256);
    to = (D3D12_TEXTURE_COPY_LOCATION){.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                       .PlacedFootprint = {.Offset = 1024, .Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, 16, 1, 1, 256}}};
    from = (D3D12_TEXTURE_COPY_LOCATION){.pResource = texture, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    D3D12_BOX rows = {0, 0, 0, 16, 1, 1};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, &rows);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    uint32_t *back = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&back) == S_OK);
    for (unsigned i = 0; i < 64; ++i) {
        uint32_t expected = 0x01000000u * (i % 255) + i;
        if (back[i] != expected || (i < 16 && back[256 + i] != expected)) {
            fprintf(stderr, "word %u: %#x and %#x, expected %#x\n", i, back[i], back[256 + i], expected);
            return 1;
        }
    }
    EXPECT(back[384 + 3] == 0xfeedface);
    ID3D12Resource_Unmap(readback, 0, NULL);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(texture);
    ID3D12Resource_Release(target);
    ID3D12Resource_Release(alias);
    ID3D12Resource_Release(second);
    ID3D12Resource_Release(first);
    EXPECT(ID3D12Heap_Release(textures) == 0);
    EXPECT(ID3D12Heap_Release(upload) == 0);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("placed resources in heaps\n");
    return 0;
}
