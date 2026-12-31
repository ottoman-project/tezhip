// ClearUnorderedAccessViewUint and Float: views a CPU heap's descriptors describe.
// A 256-byte buffer is cleared whole (raw), then words 16 to 47 (a raw view's range), then its
// first 16 bytes as R16_UINT elements; a 4 x 4 R32_FLOAT texture is cleared to 0.5, then its
// middle 2 x 2 by a rectangle with 2.0's bits through a Uint clear. R11G11B10_FLOAT packs: words 48
// to 55 cleared to floats (0.5, 1, 2) as 0x801e0380, words 56 to 63 to channel bits (1, 2, 3), and a
// 4 x 1 texture to (0.5, -1, 2), the negative green 0. A 4 x 1
// R10G10B10A2_UNORM texture is cleared to (1, 0.5, 0, 1), the half rounded either way,
// then its last texel to channel bits (1, 2, 3, 1); an R10G10B10A2_UINT
// render target to (5.9, 2000, 7, 2) as (5, 1023, 7, 2). A CPU-visible CUSTOM buffer
// transitions from COMMON to UAV for a clear and then to COPY_SOURCE. All are read back.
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

int main(void) {
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 256, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
    ID3D12Resource *buffer = NULL, *texture = NULL, *readback = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, NULL,
                                                &IID_ID3D12Resource, (void **)&buffer) == S_OK);
    D3D12_HEAP_PROPERTIES custom_heap = {.Type = D3D12_HEAP_TYPE_CUSTOM, .CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_BACK,
                                         .MemoryPoolPreference = D3D12_MEMORY_POOL_L0};
    D3D12_RESOURCE_DESC custom_desc = bd;
    custom_desc.Width = 128;
    ID3D12Resource *custom = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &custom_heap, D3D12_HEAP_FLAG_NONE, &custom_desc, D3D12_RESOURCE_STATE_COMMON, NULL,
                                                &IID_ID3D12Resource, (void **)&custom) == S_OK);
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 4, .Height = 4, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R32_FLOAT, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, NULL,
                                                &IID_ID3D12Resource, (void **)&texture) == S_OK);
    ID3D12Resource *packed = NULL;
    D3D12_RESOURCE_DESC pd = td;
    pd.Height = 1;
    pd.Format = DXGI_FORMAT_R11G11B10_FLOAT;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &pd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, NULL,
                                                &IID_ID3D12Resource, (void **)&packed) == S_OK);
    ID3D12Resource *tens = NULL;
    pd.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &pd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, NULL,
                                                &IID_ID3D12Resource, (void **)&tens) == S_OK);
    ID3D12Resource *target = NULL;
    pd.Format = DXGI_FORMAT_R10G10B10A2_UINT;
    pd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &pd, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&target) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC rtvs = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *rtv = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &rtvs, &IID_ID3D12DescriptorHeap, (void **)&rtv) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE target_view = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtv);
    ID3D12Device_CreateRenderTargetView(d, target, NULL, target_view);
    D3D12_RESOURCE_DESC rd = bd;
    rd.Width = 2304;
    rd.Flags = D3D12_RESOURCE_FLAG_NONE;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&readback) == S_OK);

    // A CPU heap of the views: the whole buffer raw, words 16-47 raw, bytes 0-15 as R16_UINT, the
    // texture.
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 9};
    ID3D12DescriptorHeap *cpu = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&cpu) == S_OK);
    UINT increment = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE h[9];
    h[0] = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(cpu);
    for (unsigned k = 1; k < hd.NumDescriptors; ++k) h[k].ptr = h[0].ptr + k * increment;
    D3D12_UNORDERED_ACCESS_VIEW_DESC whole = {.Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                              .Buffer = {0, 64, 0, 0, D3D12_BUFFER_UAV_FLAG_RAW}};
    D3D12_UNORDERED_ACCESS_VIEW_DESC part = {.Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                             .Buffer = {16, 32, 0, 0, D3D12_BUFFER_UAV_FLAG_RAW}};
    D3D12_UNORDERED_ACCESS_VIEW_DESC shorts = {.Format = DXGI_FORMAT_R16_UINT, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                               .Buffer = {0, 8, 0, 0, D3D12_BUFFER_UAV_FLAG_NONE}};
    ID3D12Device_CreateUnorderedAccessView(d, buffer, NULL, &whole, h[0]);
    ID3D12Device_CreateUnorderedAccessView(d, buffer, NULL, &part, h[1]);
    ID3D12Device_CreateUnorderedAccessView(d, buffer, NULL, &shorts, h[2]);
    ID3D12Device_CreateUnorderedAccessView(d, texture, NULL, NULL, h[3]);
    D3D12_UNORDERED_ACCESS_VIEW_DESC floats = {.Format = DXGI_FORMAT_R11G11B10_FLOAT, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                               .Buffer = {48, 8, 0, 0, D3D12_BUFFER_UAV_FLAG_NONE}};
    ID3D12Device_CreateUnorderedAccessView(d, buffer, NULL, &floats, h[4]);
    floats.Buffer.FirstElement = 56;
    ID3D12Device_CreateUnorderedAccessView(d, buffer, NULL, &floats, h[5]);
    ID3D12Device_CreateUnorderedAccessView(d, packed, NULL, NULL, h[6]);
    ID3D12Device_CreateUnorderedAccessView(d, tens, NULL, NULL, h[7]);
    D3D12_UNORDERED_ACCESS_VIEW_DESC custom_view = whole;
    custom_view.Buffer.NumElements = 32;
    ID3D12Device_CreateUnorderedAccessView(d, custom, NULL, &custom_view, h[8]);
    D3D12_GPU_DESCRIPTOR_HANDLE unused = {0};

    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    const UINT zero[4] = {0, 0, 0, 0}, word[4] = {0xabcd, 0, 0, 0}, short_value[4] = {0x1234, 0, 0, 0};
    const UINT two[4] = {0x40000000, 0, 0, 0};
    const float half[4] = {0.5f, 0, 0, 0};
    D3D12_RESOURCE_BARRIER begin = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                    .Transition = {custom, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COMMON,
                                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &begin);
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewUint(l, unused, h[8], custom, word, 0, NULL);
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewUint(l, unused, h[0], buffer, zero, 0, NULL);
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewUint(l, unused, h[1], buffer, word, 0, NULL);
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewUint(l, unused, h[2], buffer, short_value, 0, NULL);
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewFloat(l, unused, h[3], texture, half, 0, NULL);
    const D3D12_RECT middle = {1, 1, 3, 3};
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewUint(l, unused, h[3], texture, two, 1, &middle);
    const float small[4] = {0.5f, 1.0f, 2.0f, 0}, negative[4] = {0.5f, -1.0f, 2.0f, 0};
    const UINT bits[4] = {1, 2, 3, 0};
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewFloat(l, unused, h[4], buffer, small, 0, NULL);
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewUint(l, unused, h[5], buffer, bits, 0, NULL);
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewFloat(l, unused, h[6], packed, negative, 0, NULL);
    const float colour[4] = {1.0f, 0.5f, 0.0f, 1.0f};
    const UINT channels[4] = {1, 2, 3, 1};
    const D3D12_RECT last = {3, 0, 4, 1};
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewFloat(l, unused, h[7], tens, colour, 0, NULL);
    ID3D12GraphicsCommandList_ClearUnorderedAccessViewUint(l, unused, h[7], tens, channels, 1, &last);
    const float numbers[4] = {5.9f, 2000.0f, 7.0f, 2.0f};
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, target_view, numbers, 0, NULL);
    D3D12_RESOURCE_BARRIER barriers[6] = {
        {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
         .Transition = {custom, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}},
        {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
         .Transition = {buffer, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}},
        {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
         .Transition = {texture, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}},
        {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
         .Transition = {packed, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}},
        {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
         .Transition = {tens, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}},
        {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
         .Transition = {target, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE}}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 6, barriers);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, buffer, 0, 256);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 256, custom, 0, custom_desc.Width);
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                      .PlacedFootprint = {.Offset = 512, .Footprint = {DXGI_FORMAT_R32_FLOAT, 4, 2, 1, 256}}};
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = texture, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    // Rows 256 bytes apart: the readback holds the texture's first two rows from 512.
    D3D12_BOX rows = {0, 0, 0, 4, 2, 1};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, &rows);
    // The packed texture's row from 1024.
    D3D12_TEXTURE_COPY_LOCATION packed_to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                             .PlacedFootprint = {.Offset = 1024, .Footprint = {DXGI_FORMAT_R11G11B10_FLOAT, 4, 1, 1, 256}}};
    D3D12_TEXTURE_COPY_LOCATION packed_from = {.pResource = packed, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &packed_to, 0, 0, 0, &packed_from, NULL);
    // The other one's from 1536.
    packed_to.PlacedFootprint.Offset = 1536;
    packed_to.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
    packed_from.pResource = tens;
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &packed_to, 0, 0, 0, &packed_from, NULL);
    // The integer target's from 2048.
    packed_to.PlacedFootprint.Offset = 2048;
    packed_to.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R10G10B10A2_UINT;
    packed_from.pResource = target;
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &packed_to, 0, 0, 0, &packed_from, NULL);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    int failed = 0;
    const uint32_t *words = (const uint32_t *)bytes;
    for (unsigned i = 0; i < 64; ++i) {
        uint32_t expected = i < 4 ? 0x12341234u : i >= 16 && i < 48 ? 0xabcdu : i >= 48 && i < 56 ? 0x801e0380u : i >= 56 ? 0x00c01001u : 0;
        if (words[i] != expected) {
            fprintf(stderr, "word %u: %#x, expected %#x\n", i, words[i], expected);
            failed = 1;
        }
    }
    for (unsigned i = 0; i < custom_view.Buffer.NumElements; ++i) EXPECT(words[64 + i] == word[0]);
    for (unsigned y = 0; y < 2; ++y)
        for (unsigned x = 0; x < 4; ++x) {
            float value;
            memcpy(&value, bytes + 512 + 256 * y + 4 * x, 4);
            float expected = y == 1 && x >= 1 && x < 3 ? 2.0f : 0.5f;
            if (value != expected) {
                fprintf(stderr, "texel (%u,%u): %g, expected %g\n", x, y, value, expected);
                failed = 1;
            }
        }
    for (unsigned x = 0; x < 4; ++x) {
        uint32_t texel;
        memcpy(&texel, bytes + 1024 + 4 * x, 4);
        if (texel != 0x80000380u) {
            fprintf(stderr, "packed texel %u: %#x, expected 0x80000380\n", x, texel);
            failed = 1;
        }
    }
    for (unsigned x = 0; x < 4; ++x) {
        uint32_t texel;
        memcpy(&texel, bytes + 1536 + 4 * x, 4);
        const uint32_t half_down = 3u << 30 | 511u << 10 | 1023u, half_up = 3u << 30 | 512u << 10 | 1023u;
        if (x < 3 ? texel != half_down && texel != half_up : texel != (1u << 30 | 3u << 20 | 2u << 10 | 1u)) {
            fprintf(stderr, "ten-bit texel %u: %#x\n", x, texel);
            failed = 1;
        }
        memcpy(&texel, bytes + 2048 + 4 * x, 4);
        if (texel != (2u << 30 | 7u << 20 | 1023u << 10 | 5u)) {
            fprintf(stderr, "integer target texel %u: %#x\n", x, texel);
            failed = 1;
        }
    }
    ID3D12Resource_Unmap(readback, 0, NULL);
    EXPECT(!failed);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12DescriptorHeap_Release(cpu);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(target);
    ID3D12DescriptorHeap_Release(rtv);
    ID3D12Resource_Release(tens);
    ID3D12Resource_Release(packed);
    ID3D12Resource_Release(texture);
    ID3D12Resource_Release(custom);
    ID3D12Resource_Release(buffer);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("cleared UAVs\n");
    return 0;
}
