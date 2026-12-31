// Textures of many formats and shapes: each is uploaded subresource by
// subresource through GetCopyableFootprints' layout, copied whole into a second texture with
// CopyResource, and read back the same way; every row must come back as written. Footprints are
// checked against Direct3D's layout, and descriptions Direct3D refuses are refused. Block formats' levels smaller than a
// block are copied as whole blocks, as Direct3D 12 measures them (and one such level into a texture of another such size).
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

struct Case {
    const char *name;
    D3D12_RESOURCE_DIMENSION dimension;
    DXGI_FORMAT format;
    UINT64 width;
    UINT height;
    UINT16 depth_or_layers;
    UINT16 mips;
};

static const struct Case cases[] = {
    {"rgba8 2d array mips", D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R8G8B8A8_UNORM, 64, 32, 2, 3},
    {"r32f odd", D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R32_FLOAT, 17, 9, 1, 1},
    {"rg16f full chain", D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R16G16_FLOAT, 8, 8, 1, 0},
    {"bc1 mips", D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_BC1_UNORM, 16, 16, 1, 2},
    {"r8 3d mips", D3D12_RESOURCE_DIMENSION_TEXTURE3D, DXGI_FORMAT_R8_UNORM, 8, 8, 4, 2},
    {"rgba8 1d array", D3D12_RESOURCE_DIMENSION_TEXTURE1D, DXGI_FORMAT_R8G8B8A8_UNORM, 32, 1, 3, 1},
    {"rgba32f", D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R32G32B32A32_FLOAT, 4, 4, 1, 1},
    // Levels smaller than a block (2x2, 1x1), which footprints give as whole 4x4 blocks and copies take whole.
    {"bc1 full chain", D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_BC1_UNORM, 16, 16, 1, 0},
    {"bc7 full chain array", D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_BC7_UNORM, 8, 8, 2, 0},
};

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 width, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = width, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static HRESULT texture(ID3D12Device *d, const struct Case *c, D3D12_HEAP_TYPE type, D3D12_TEXTURE_LAYOUT layout, ID3D12Resource **out) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = c->dimension, .Width = c->width, .Height = c->height,
                                .DepthOrArraySize = c->depth_or_layers, .MipLevels = c->mips, .Format = c->format,
                                .SampleDesc = {1, 0}, .Layout = layout};
    *out = NULL;
    return ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)out);
}

static void transition(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}

// The byte at a footprint's subresource, slice, row and column.
static uint8_t pattern(unsigned sub, unsigned z, unsigned row, unsigned col) { return (uint8_t)(sub * 61 + z * 29 + row * 7 + col * 3 + 1); }

int main(void) {
    const char *route = getenv("TEZHIP_D3D12_TARGET");
    const int metal = !route || strcmp(route, "vulkan") != 0;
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
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    // Footprints as Direct3D lays them out: a 4x4 RGBA8 texture's rows 256 bytes apart, its
    // total the last row's end; a 2-level 16x16 BC1 texture's second level at 512.
    {
        D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 4, .Height = 4, .DepthOrArraySize = 1,
                                    .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}};
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp[2];
        UINT rows[2];
        UINT64 row_bytes[2], total = 0;
        ID3D12Device_GetCopyableFootprints(d, &desc, 0, 1, 0, fp, rows, row_bytes, &total);
        EXPECT(fp[0].Offset == 0 && fp[0].Footprint.RowPitch == 256 && fp[0].Footprint.Width == 4 && rows[0] == 4 && row_bytes[0] == 16);
        EXPECT(total == 256 * 3 + 16);
        desc.Width = 16;
        desc.Height = 16;
        desc.MipLevels = 2;
        desc.Format = DXGI_FORMAT_BC1_UNORM;
        ID3D12Device_GetCopyableFootprints(d, &desc, 0, 2, 0, fp, rows, row_bytes, &total);
        EXPECT(fp[0].Footprint.RowPitch == 256 && rows[0] == 4 && row_bytes[0] == 32);
        EXPECT(fp[1].Offset == 1024 && rows[1] == 2 && row_bytes[1] == 16 && total == 1024 + 256 + 16);
        // A subresource past the last: nothing but total bytes of UINT64_MAX.
        ID3D12Device_GetCopyableFootprints(d, &desc, 1, 2, 0, fp, rows, row_bytes, &total);
        EXPECT(total == UINT64_MAX);
    }

    // Descriptions Direct3D refuses: a texture in an upload heap, a row-major texture. More levels
    // than its chain has it takes (each past the chain 1x1), and keeps them in the description.
    {
        ID3D12Resource *r = NULL;
        EXPECT(texture(d, &cases[0], D3D12_HEAP_TYPE_UPLOAD, D3D12_TEXTURE_LAYOUT_UNKNOWN, &r) == E_INVALIDARG && !r);
        EXPECT(texture(d, &cases[0], D3D12_HEAP_TYPE_DEFAULT, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, &r) == E_INVALIDARG && !r);
        struct Case deep = cases[1];
        deep.mips = 6;
        EXPECT(texture(d, &deep, D3D12_HEAP_TYPE_DEFAULT, D3D12_TEXTURE_LAYOUT_UNKNOWN, &r) == S_OK && r);
        if (r) {
            D3D12_RESOURCE_DESC kept = ID3D12Resource_GetDesc(r);
            EXPECT(kept.MipLevels == 6);
            ID3D12Resource_Release(r);
        }
    }

    UINT64 value = 0;
    for (unsigned n = 0; n < sizeof cases / sizeof cases[0]; ++n) {
        const struct Case *c = &cases[n];
        ID3D12Resource *t = NULL, *copy = NULL;
        if (texture(d, c, D3D12_HEAP_TYPE_DEFAULT, D3D12_TEXTURE_LAYOUT_UNKNOWN, &t) != S_OK ||
            texture(d, c, D3D12_HEAP_TYPE_DEFAULT, D3D12_TEXTURE_LAYOUT_UNKNOWN, &copy) != S_OK) {
            fprintf(stderr, "%s: textures not made\n", c->name);
            return 1;
        }
        D3D12_RESOURCE_DESC desc = ID3D12Resource_GetDesc(t);
        EXPECT(desc.MipLevels != 0);
        unsigned layers = c->dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? 1 : c->depth_or_layers;
        unsigned count = desc.MipLevels * layers;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp[32];
        UINT rows[32];
        UINT64 row_bytes[32], total = 0;
        EXPECT(count <= 32);
        ID3D12Device_GetCopyableFootprints(d, &desc, 0, count, 0, fp, rows, row_bytes, &total);
        EXPECT(total != UINT64_MAX && total != 0);
        ID3D12Resource *upload = buffer(d, D3D12_HEAP_TYPE_UPLOAD, total, D3D12_RESOURCE_STATE_GENERIC_READ);
        ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, total, D3D12_RESOURCE_STATE_COPY_DEST);
        EXPECT(upload && readback);
        uint8_t *bytes = NULL;
        EXPECT(ID3D12Resource_Map(upload, 0, NULL, (void **)&bytes) == S_OK);
        for (unsigned s = 0; s < count; ++s) {
            EXPECT(fp[s].Offset % 512 == 0 && fp[s].Footprint.RowPitch % 256 == 0);
            for (unsigned z = 0; z < fp[s].Footprint.Depth; ++z)
                for (unsigned r = 0; r < rows[s]; ++r)
                    for (unsigned b = 0; b < row_bytes[s]; ++b)
                        bytes[fp[s].Offset + (z * rows[s] + r) * fp[s].Footprint.RowPitch + b] = pattern(s, z, r, b);
        }
        ID3D12Resource_Unmap(upload, 0, NULL);
        EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
        EXPECT(ID3D12GraphicsCommandList_Reset(l, a, NULL) == S_OK);
        for (unsigned s = 0; s < count; ++s) {
            D3D12_TEXTURE_COPY_LOCATION to = {.pResource = t, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = s};
            D3D12_TEXTURE_COPY_LOCATION from = {.pResource = upload, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = fp[s]};
            ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
        }
        transition(l, t, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
        ID3D12GraphicsCommandList_CopyResource(l, copy, t);
        transition(l, copy, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
        for (unsigned s = 0; s < count; ++s) {
            D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = fp[s]};
            D3D12_TEXTURE_COPY_LOCATION from = {.pResource = copy, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = s};
            ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
        }
        EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
        ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
        ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
        EXPECT(ID3D12CommandQueue_Signal(q, f, ++value) == S_OK);
        EXPECT(ID3D12Fence_SetEventOnCompletion(f, value, NULL) == S_OK);
        EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
        unsigned wrong = 0;
        for (unsigned s = 0; s < count; ++s)
            for (unsigned z = 0; z < fp[s].Footprint.Depth; ++z)
                for (unsigned r = 0; r < rows[s]; ++r)
                    for (unsigned b = 0; b < row_bytes[s]; ++b)
                        if (bytes[fp[s].Offset + (z * rows[s] + r) * fp[s].Footprint.RowPitch + b] != pattern(s, z, r, b) && wrong++ < 3)
                            fprintf(stderr, "%s: subresource %u slice %u row %u byte %u: %u, expected %u\n", c->name, s, z, r, b,
                                    bytes[fp[s].Offset + (z * rows[s] + r) * fp[s].Footprint.RowPitch + b], pattern(s, z, r, b));
        ID3D12Resource_Unmap(readback, 0, NULL);
        EXPECT(wrong == 0);
        // A level smaller than a block into a texture of another such size (both one 4x4 block): the 16x16 BC1 chain's
        // 2x2 level into a 1x3 texture, whose one block reads back as the level's. Metal alone: host Vulkan's image copies
        // take one extent for both images (MoltenVK blits it as is), which such a copy has not.
        if (metal && c->format == DXGI_FORMAT_BC1_UNORM && count == 5) {
            struct Case tall = {"bc1 1x3", D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_BC1_UNORM, 1, 3, 1, 1};
            ID3D12Resource *small = NULL;
            EXPECT(texture(d, &tall, D3D12_HEAP_TYPE_DEFAULT, D3D12_TEXTURE_LAYOUT_UNKNOWN, &small) == S_OK);
            EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
            EXPECT(ID3D12GraphicsCommandList_Reset(l, a, NULL) == S_OK);
            D3D12_TEXTURE_COPY_LOCATION to = {.pResource = small, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
            D3D12_TEXTURE_COPY_LOCATION from = {.pResource = copy, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 3};
            ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
            transition(l, small, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION back = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = fp[0]};
            D3D12_TEXTURE_COPY_LOCATION block = {.pResource = small, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
            D3D12_BOX one = {0, 0, 0, 4, 4, 1};
            ID3D12GraphicsCommandList_CopyTextureRegion(l, &back, 0, 0, 0, &block, &one);
            EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
            ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
            EXPECT(ID3D12CommandQueue_Signal(q, f, ++value) == S_OK);
            EXPECT(ID3D12Fence_SetEventOnCompletion(f, value, NULL) == S_OK);
            EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
            for (unsigned b = 0; b < 8; ++b)
                if (bytes[fp[0].Offset + b] != pattern(3, 0, 0, b) && wrong++ < 3)
                    fprintf(stderr, "bc1 1x3: byte %u: %u, expected %u\n", b, bytes[fp[0].Offset + b], pattern(3, 0, 0, b));
            ID3D12Resource_Unmap(readback, 0, NULL);
            EXPECT(wrong == 0);
            ID3D12Resource_Release(small);
        }
        ID3D12Resource_Release(upload);
        ID3D12Resource_Release(readback);
        ID3D12Resource_Release(copy);
        ID3D12Resource_Release(t);
    }
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("%u textures round-tripped\n", (unsigned)(sizeof cases / sizeof cases[0]));
    return 0;
}
