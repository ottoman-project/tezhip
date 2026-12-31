// Tiled resources: reserved resources on Metal 4's placement-sparse resources.
// - Without a tier (host Vulkan; Metal where the self-test fails): CreateReservedResource refused.
// - GetResourceTiling of a 3-tile buffer and of a 512x512 RGBA8 texture of 10 levels (16 + 4 + 1
//   standard tiles, 7 packed levels in one tile).
// - A 256x256 RGBA8 texture of 2x2 tiles: (0,0) mapped to heap tile 0, (1,0) to heap tile 0 too
//   (aliasing it), (1,1) to heap tile 1, (0,1) null. A copy of a pattern into all of it, read back:
//   (1,1) holds its part, (0,0) and (1,0) the same texels (one of their parts), (0,1) zeros.
//   CopyTiles of tile (1,1) to a buffer gives its texels row by row; CopyTileMappings gives a
//   second texture's tile (0,0) the first's tile (1,1).
// - The 10-level texture's tail mapped: its level 5 (16x16) takes a copy and gives it back.
// - A 2-tile buffer with tile 0 mapped: a copy into all of it keeps tile 0 and reads zeros from
//   tile 1. Skipped with TEZHIP_D3D12_TILED=textures, which reports the tier where reserved
//   textures alone map (macOS 26.3's sparse buffers ignore their mappings).
// - Map and GetHeapProperties of a reserved resource: E_INVALIDARG.
// - Residency: status.cs.dxil and status.cs.dxbc read texel (5, 5) of each of the 2x2-tile
//   texture's tiles; CheckAccessFullyMapped is true but for the null tile (0,1), and the status
//   is 1 (DXIL) or 0xffffffff (DXBC) where resident, else 0.
// Arguments: status.cs.dxil, status.cs.dxbc (tests/d3d12/status_cs.py).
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

enum { SIDE = 256, PITCH = SIDE * 4, TILE = 65536 };

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 width, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = width, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static ID3D12Resource *reserved_texture(ID3D12Device *d, UINT width, UINT levels) {
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = width, .Height = width, .DepthOrArraySize = 1,
                                .MipLevels = (UINT16)levels, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                                .Layout = D3D12_TEXTURE_LAYOUT_64KB_UNDEFINED_SWIZZLE};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateReservedResource(d, &desc, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static ID3D12Heap *heap(ID3D12Device *d, UINT64 size, D3D12_HEAP_FLAGS flags) {
    D3D12_HEAP_DESC desc = {.SizeInBytes = size, .Properties = {.Type = D3D12_HEAP_TYPE_DEFAULT}, .Flags = flags};
    ID3D12Heap *h = NULL;
    if (ID3D12Device_CreateHeap(d, &desc, &IID_ID3D12Heap, (void **)&h) != S_OK) return NULL;
    return h;
}

static void *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *data = malloc(*size);
    if (data && fread(data, 1, *size, f) != *size) { free(data); data = NULL; }
    fclose(f);
    return data;
}

static uint32_t pattern(int x, int y) { return (uint32_t)(x & 255) | ((uint32_t)(y & 255) << 8) | (0x40u << 16) | (0xffu << 24); }

static HRESULT run(ID3D12Device *d, ID3D12CommandQueue *q, ID3D12CommandAllocator *a, ID3D12GraphicsCommandList *l, ID3D12Fence *f,
                   UINT64 *value) {
    HRESULT closed = ID3D12GraphicsCommandList_Close(l);
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l);
    ID3D12CommandQueue_Signal(q, f, ++*value);
    ID3D12Fence_SetEventOnCompletion(f, *value, NULL);
    ID3D12CommandAllocator_Reset(a);
    ID3D12GraphicsCommandList_Reset(l, a, NULL);
    (void)d;
    return closed;
}

static void copy_texture(ID3D12GraphicsCommandList *l, ID3D12Resource *to, UINT to_sub, ID3D12Resource *from, UINT64 offset, UINT width,
                         UINT height, int into_texture) {
    D3D12_TEXTURE_COPY_LOCATION tex = {.pResource = to, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = to_sub};
    D3D12_TEXTURE_COPY_LOCATION buf = {.pResource = from, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    buf.PlacedFootprint = (D3D12_PLACED_SUBRESOURCE_FOOTPRINT){offset, {DXGI_FORMAT_R8G8B8A8_UNORM, width, height, 1, width * 4 < 256 ? 256 : width * 4}};
    if (into_texture)
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &tex, 0, 0, 0, &buf, NULL);
    else
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &buf, 0, 0, 0, &tex, NULL);
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    size_t dxil_size = 0, dxbc_size = 0;
    void *cs_dxil = read_file(argv[1], &dxil_size), *cs_dxbc = read_file(argv[2], &dxbc_size);
    EXPECT(cs_dxil && cs_dxbc);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    const char *override = getenv("TEZHIP_D3D12_TILED");
    int buffers = !override || strcmp(override, "textures") != 0;
    D3D12_FEATURE_DATA_D3D12_OPTIONS options = {0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof options) == S_OK);
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 3 * TILE - 100, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *rb = NULL;
    if (options.TiledResourcesTier == D3D12_TILED_RESOURCES_TIER_NOT_SUPPORTED) {
        EXPECT(ID3D12Device_CreateReservedResource(d, &bd, D3D12_RESOURCE_STATE_COMMON, NULL, &IID_ID3D12Resource, (void **)&rb) ==
               E_INVALIDARG && !rb);
        EXPECT(ID3D12Device_Release(d) == 0);
        printf("tiled: not reported\n");
        return 0;
    }
    EXPECT(options.TiledResourcesTier == D3D12_TILED_RESOURCES_TIER_2);

    // GetResourceTiling.
    EXPECT(ID3D12Device_CreateReservedResource(d, &bd, D3D12_RESOURCE_STATE_COMMON, NULL, &IID_ID3D12Resource, (void **)&rb) == S_OK);
    UINT total = 0, count = 4;
    D3D12_PACKED_MIP_INFO packed;
    D3D12_TILE_SHAPE shape;
    D3D12_SUBRESOURCE_TILING tilings[16];
    ID3D12Device_GetResourceTiling(d, rb, &total, &packed, &shape, &count, 0, tilings);
    EXPECT(total == 3 && count == 1 && tilings[0].WidthInTiles == 3 && packed.NumPackedMips == 0 && packed.NumTilesForPackedMips == 0);
    EXPECT(shape.WidthInTexels == 65536 && shape.HeightInTexels == 1 && shape.DepthInTexels == 1);
    void *mapped = NULL;
    D3D12_HEAP_PROPERTIES props;
    EXPECT(ID3D12Resource_Map(rb, 0, NULL, &mapped) == E_INVALIDARG && !mapped);
    EXPECT(ID3D12Resource_GetHeapProperties(rb, &props, NULL) == E_INVALIDARG);
    EXPECT(ID3D12Resource_GetGPUVirtualAddress(rb) != 0);
    ID3D12Resource *mipped = reserved_texture(d, 512, 10);
    EXPECT(mipped);
    count = 16;
    ID3D12Device_GetResourceTiling(d, mipped, &total, &packed, &shape, &count, 0, tilings);
    EXPECT(shape.WidthInTexels == 128 && shape.HeightInTexels == 128 && shape.DepthInTexels == 1);
    EXPECT(packed.NumStandardMips == 3 && packed.NumPackedMips == 7 && packed.NumTilesForPackedMips == 1 &&
           packed.StartTileIndexInOverallResource == 21 && total == 22 && count == 10);
    EXPECT(tilings[0].WidthInTiles == 4 && tilings[0].HeightInTiles == 4 && tilings[1].WidthInTiles == 2 &&
           tilings[1].StartTileIndexInOverallResource == 16 && tilings[2].StartTileIndexInOverallResource == 20 &&
           tilings[3].StartTileIndexInOverallResource == D3D12_PACKED_TILE);
    // A layout other than 64KB_UNDEFINED_SWIZZLE is refused for textures, as one other than
    // ROW_MAJOR is for buffers.
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 64, .Height = 64, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}};
    ID3D12Resource *refused = NULL;
    EXPECT(ID3D12Device_CreateReservedResource(d, &td, D3D12_RESOURCE_STATE_COMMON, NULL, &IID_ID3D12Resource, (void **)&refused) ==
           E_INVALIDARG && !refused);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    UINT64 fence_value = 0;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);

    // The pattern (256x256 texels), and readback room for four copies of it and more.
    ID3D12Resource *upload = buffer(d, D3D12_HEAP_TYPE_UPLOAD, PITCH * SIDE + 2 * TILE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, 4 * PITCH * SIDE + 2 * TILE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(upload && readback);
    uint32_t *texels = NULL;
    EXPECT(ID3D12Resource_Map(upload, 0, NULL, (void **)&texels) == S_OK);
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x) texels[y * SIDE + x] = pattern(x, y);
    // A 16x16 block for level 5 at PITCH * SIDE (rows 256 bytes apart), and words for the buffer case.
    uint32_t *block = texels + SIDE * SIDE;
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 64; ++x) block[y * 64 + x] = x < 16 ? 0x80000000u | (uint32_t)(y * 16 + x) : 0;
    uint32_t *words = texels + SIDE * SIDE + 1024;
    for (int i = 0; i < 2 * TILE / 4 - 1024; ++i) words[i] = 0x51000000u + (uint32_t)i;
    ID3D12Resource_Unmap(upload, 0, NULL);

    // The 256x256 texture's tiles.
    ID3D12Resource *t = reserved_texture(d, SIDE, 1), *t2 = reserved_texture(d, SIDE, 1);
    ID3D12Heap *th = heap(d, 4 * TILE, D3D12_HEAP_FLAG_DENY_BUFFERS | D3D12_HEAP_FLAG_DENY_RT_DS_TEXTURES);
    EXPECT(t && t2 && th);
    D3D12_TILED_RESOURCE_COORDINATE coords[4] = {{0, 0, 0, 0}, {1, 0, 0, 0}, {1, 1, 0, 0}, {0, 1, 0, 0}};
    D3D12_TILE_RANGE_FLAGS flags[4] = {D3D12_TILE_RANGE_FLAG_NONE, D3D12_TILE_RANGE_FLAG_NONE, D3D12_TILE_RANGE_FLAG_NONE,
                                       D3D12_TILE_RANGE_FLAG_NULL};
    UINT offsets[4] = {0, 0, 1, 0}, counts[4] = {1, 1, 1, 1};
    ID3D12CommandQueue_UpdateTileMappings(q, t, 4, coords, NULL, th, 4, flags, offsets, counts, D3D12_TILE_MAPPING_FLAG_NONE);
    copy_texture(l, t, 0, upload, 0, SIDE, SIDE, 1);
    D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                      .Transition = {t, 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    copy_texture(l, t, 0, readback, 0, SIDE, SIDE, 0);
    // CopyTiles of tile (1,1) to the readback buffer after the texture's copy.
    D3D12_TILE_REGION_SIZE one = {1, FALSE, 0, 0, 0};
    ID3D12GraphicsCommandList_CopyTiles(l, t, &coords[2], &one, readback, PITCH * SIDE, D3D12_TILE_COPY_FLAG_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
    EXPECT(run(d, q, a, l, f, &fence_value) == S_OK);
    // CopyTileMappings: t2's tile (0,0) takes t's tile (1,1).
    ID3D12CommandQueue_CopyTileMappings(q, t2, &coords[0], t, &coords[2], &one, D3D12_TILE_MAPPING_FLAG_NONE);
    D3D12_BOX tile_box = {0, 0, 0, 128, 128, 1};
    D3D12_TEXTURE_COPY_LOCATION src2 = {.pResource = t2, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    D3D12_TEXTURE_COPY_LOCATION dst2 = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    dst2.PlacedFootprint = (D3D12_PLACED_SUBRESOURCE_FOOTPRINT){PITCH * SIDE + TILE, {DXGI_FORMAT_R8G8B8A8_UNORM, 128, 128, 1, 512}};
    barrier.Transition.pResource = t2;
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &dst2, 0, 0, 0, &src2, &tile_box);
    EXPECT(run(d, q, a, l, f, &fence_value) == S_OK);

    const uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    const uint32_t *got = (const uint32_t *)bytes;
    int bad = 0;
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x) {
            uint32_t v = got[y * SIDE + x], expect;
            if (x >= 128 && y >= 128) expect = pattern(x, y);
            else if (x < 128 && y >= 128) expect = 0;
            else {
                // (0,0) and (1,0) share memory: both hold one of their parts.
                uint32_t left = got[y * SIDE + (x & 127)], right = got[y * SIDE + 128 + (x & 127)];
                expect = (left == right && (left == pattern(x & 127, y) || left == pattern(128 + (x & 127), y))) ? v : ~v;
            }
            if (v != expect && bad++ < 4) fprintf(stderr, "texel (%d, %d): %08x, expected %08x\n", x, y, v, expect);
        }
    const uint32_t *tile = (const uint32_t *)(bytes + PITCH * SIDE), *copied = (const uint32_t *)(bytes + PITCH * SIDE + TILE);
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            if (tile[y * 128 + x] != pattern(128 + x, 128 + y) && bad++ < 8) fprintf(stderr, "CopyTiles (%d, %d): %08x\n", x, y, tile[y * 128 + x]);
            if (copied[y * 128 + x] != pattern(128 + x, 128 + y) && bad++ < 12)
                fprintf(stderr, "CopyTileMappings (%d, %d): %08x\n", x, y, copied[y * 128 + x]);
        }
    ID3D12Resource_Unmap(readback, 0, NULL);
    EXPECT(bad == 0);

    // Residency: each program over t, its 16 words at 64 * program of a UAV buffer.
    ID3D12RootSignature *rs = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, cs_dxil, dxil_size, &IID_ID3D12RootSignature, (void **)&rs) == S_OK);
    ID3D12PipelineState *programs[2] = {NULL, NULL};
    for (int k = 0; k < 2; ++k) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {.pRootSignature = rs, .CS = {k == 0 ? cs_dxil : cs_dxbc, k == 0 ? dxil_size : dxbc_size}};
        EXPECT(ID3D12Device_CreateComputePipelineState(d, &cd, &IID_ID3D12PipelineState, (void **)&programs[k]) == S_OK);
    }
    D3D12_HEAP_PROPERTIES gpu_heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC od = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 128, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
                              .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
    ID3D12Resource *results = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu_heap, D3D12_HEAP_FLAG_NONE, &od, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, NULL,
                                                &IID_ID3D12Resource, (void **)&results) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 4,
                                     .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *views = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&views) == S_OK);
    UINT step = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(views);
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(views);
    for (int k = 0; k < 2; ++k) {
        D3D12_CPU_DESCRIPTOR_HANDLE at = {cpu.ptr + (2 * k) * step};
        ID3D12Device_CreateShaderResourceView(d, t, NULL, at);
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = DXGI_FORMAT_UNKNOWN, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER};
        ud.Buffer.FirstElement = 16 * (UINT64)k;
        ud.Buffer.NumElements = 16;
        ud.Buffer.StructureByteStride = 4;
        at.ptr += step;
        ID3D12Device_CreateUnorderedAccessView(d, results, NULL, &ud, at);
    }
    barrier.Transition.pResource = t;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, rs);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &views);
    for (int k = 0; k < 2; ++k) {
        ID3D12GraphicsCommandList_SetPipelineState(l, programs[k]);
        D3D12_GPU_DESCRIPTOR_HANDLE table = {gpu.ptr + (UINT64)(2 * k) * step};
        ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 0, table);
        ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    }
    D3D12_RESOURCE_BARRIER ob = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                 .Transition = {results, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                                D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &ob);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, results, 0, 128);
    EXPECT(run(d, q, a, l, f, &fence_value) == S_OK);
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    got = (const uint32_t *)bytes;
    for (int k = 0; k < 4; ++k) {
        const uint32_t mapped = k != 2;
        // DXIL: mapped, the status (1 or 0), mapped by SampleLevel; DXBC: mapped, the status
        // (0xffffffff or 0).
        if (got[k] != mapped || got[4 + k] != mapped || got[8 + k] != mapped) {
            if (bad++ < 4) fprintf(stderr, "DXIL tile %d: %u %u %u\n", k, got[k], got[4 + k], got[8 + k]);
        }
        if (got[16 + k] != mapped || got[20 + k] != (mapped ? 0xffffffffu : 0)) {
            if (bad++ < 8) fprintf(stderr, "DXBC tile %d: %u %08x\n", k, got[16 + k], got[20 + k]);
        }
    }
    ID3D12Resource_Unmap(readback, 0, NULL);
    EXPECT(bad == 0);
    ID3D12PipelineState_Release(programs[0]);
    ID3D12PipelineState_Release(programs[1]);
    ID3D12DescriptorHeap_Release(views);
    ID3D12Resource_Release(results);
    ID3D12RootSignature_Release(rs);

    // The 10-level texture's tail: level 5 (16x16) takes the block.
    ID3D12Heap *tail_heap = heap(d, TILE, D3D12_HEAP_FLAG_DENY_BUFFERS | D3D12_HEAP_FLAG_DENY_RT_DS_TEXTURES);
    EXPECT(tail_heap);
    D3D12_TILED_RESOURCE_COORDINATE tail = {0, 0, 0, 3};
    UINT zero = 0;
    ID3D12CommandQueue_UpdateTileMappings(q, mipped, 1, &tail, &one, tail_heap, 1, NULL, &zero, NULL, D3D12_TILE_MAPPING_FLAG_NONE);
    // ResourceBarrier from COPY_DEST to COPY_SOURCE for level 5, after the copy in.
    D3D12_TEXTURE_COPY_LOCATION level5 = {.pResource = mipped, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 5};
    D3D12_TEXTURE_COPY_LOCATION in5 = {.pResource = upload, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    in5.PlacedFootprint = (D3D12_PLACED_SUBRESOURCE_FOOTPRINT){PITCH * SIDE, {DXGI_FORMAT_R8G8B8A8_UNORM, 16, 16, 1, 256}};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &level5, 0, 0, 0, &in5, NULL);
    barrier.Transition.pResource = mipped;
    barrier.Transition.Subresource = 5;
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION out5 = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    out5.PlacedFootprint = (D3D12_PLACED_SUBRESOURCE_FOOTPRINT){0, {DXGI_FORMAT_R8G8B8A8_UNORM, 16, 16, 1, 256}};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &out5, 0, 0, 0, &level5, NULL);
    EXPECT(run(d, q, a, l, f, &fence_value) == S_OK);
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    got = (const uint32_t *)bytes;
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
            if (got[y * 64 + x] != (0x80000000u | (uint32_t)(y * 16 + x)) && bad++ < 4) fprintf(stderr, "level 5 (%d, %d): %08x\n", x, y, got[y * 64 + x]);
    ID3D12Resource_Unmap(readback, 0, NULL);
    EXPECT(bad == 0);

    // Buffers: tile 0 of a 2-tile buffer mapped.
    int buffer_cases = 0;
    if (buffers) {
        D3D12_RESOURCE_DESC two = bd;
        two.Width = 2 * TILE;
        ID3D12Resource *rb2 = NULL;
        EXPECT(ID3D12Device_CreateReservedResource(d, &two, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&rb2) == S_OK);
        ID3D12Heap *bh = heap(d, TILE, D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS);
        EXPECT(bh);
        D3D12_TILED_RESOURCE_COORDINATE first = {0, 0, 0, 0};
        ID3D12CommandQueue_UpdateTileMappings(q, rb2, 1, &first, &one, bh, 1, NULL, &zero, NULL, D3D12_TILE_MAPPING_FLAG_NONE);
        ID3D12GraphicsCommandList_CopyBufferRegion(l, rb2, 0, upload, PITCH * SIDE + 4096, 2 * TILE - 4096);
        D3D12_RESOURCE_BARRIER bb = barrier;
        bb.Transition.pResource = rb2;
        bb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &bb);
        ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, rb2, 0, 2 * TILE - 4096);
        EXPECT(run(d, q, a, l, f, &fence_value) == S_OK);
        EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
        got = (const uint32_t *)bytes;
        for (int i = 0; i < (2 * TILE - 4096) / 4; ++i) {
            uint32_t expect = i < TILE / 4 ? 0x51000000u + (uint32_t)i : 0;
            if (got[i] != expect && bad++ < 4) fprintf(stderr, "buffer word %d: %08x, expected %08x\n", i, got[i], expect);
        }
        ID3D12Resource_Unmap(readback, 0, NULL);
        EXPECT(bad == 0);
        ID3D12Heap_Release(bh);
        ID3D12Resource_Release(rb2);
        buffer_cases = 1;
    }

    ID3D12Heap_Release(tail_heap);
    ID3D12Heap_Release(th);
    ID3D12Resource_Release(t);
    ID3D12Resource_Release(t2);
    ID3D12Resource_Release(mipped);
    ID3D12Resource_Release(rb);
    ID3D12Resource_Release(upload);
    ID3D12Resource_Release(readback);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("tiled: textures%s\n", buffer_cases ? " and buffers" : "");
    return 0;
}
