// CopyTextureRegion from one buffer into one texture, many times in a list: host
// Vulkan's encoder takes those that follow each other as one command where none overwrites another, and slices evenly spaced as one
// region. Random boxes of an array's levels, a volume's and a block-compressed array's, with runs of slices evenly spaced, almost
// evenly, backwards and twice over. Readbacks also target disjoint and overlapping ranges of the same buffer.
// The CPU does the same, and every subresource and the padding between those readbacks are compared.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdlib.h>
#include "../scene/model.h"
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

enum { SOURCE = 1 << 20, MIPS = 3, COPIES = 300, SCRATCH = 64 << 10 };

// A texture's shape: `block` texels a side of `bytes` bytes each.
typedef struct { const char *name; DXGI_FORMAT format; int volume; UINT width, height, slices, mips, block, bytes; } Kind;
static const Kind kinds[] = {
    {"array", DXGI_FORMAT_R8G8B8A8_UINT, 0, 16, 16, 8, MIPS, 1, 4},
    {"volume", DXGI_FORMAT_R16G16_UINT, 1, 16, 12, 24, MIPS, 1, 4},
    {"blocks", DXGI_FORMAT_BC1_UNORM, 0, 32, 32, 6, MIPS, 4, 8},
    {"block volume", DXGI_FORMAT_BC3_UNORM, 1, 16, 32, 8, 2, 4, 16},
};

static uint32_t most(uint32_t a, uint32_t b) { return a > b ? a : b; }

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 size, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = size, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
                                .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    HRESULT made = ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return made == S_OK ? r : NULL;
}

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
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    ID3D12Resource *source = buffer(d, D3D12_HEAP_TYPE_UPLOAD, SOURCE, D3D12_RESOURCE_STATE_GENERIC_READ);
    EXPECT(source);
    uint8_t *data = NULL;
    EXPECT(ID3D12Resource_Map(source, 0, NULL, (void **)&data) == S_OK);
    for (size_t i = 0; i < SOURCE; i += 4) {
        const uint32_t word = pick(1 << 24) * 2654435761u;
        memcpy(data + i, &word, 4);
    }
    UINT64 fence = 0;
    for (size_t kind = 0; kind < sizeof kinds / sizeof kinds[0]; kind++)
        for (int round = 0; round < 4; round++) {
            const Kind k = kinds[kind];
            D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
            D3D12_RESOURCE_DESC desc = {.Dimension = k.volume ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = k.width,
                                        .Height = k.height, .DepthOrArraySize = (UINT16)k.slices, .MipLevels = (UINT16)k.mips, .Format = k.format, .SampleDesc = {1, 0}};
            ID3D12Resource *texture = NULL;
            EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource,
                                                        (void **)&texture) == S_OK);
            const UINT count = k.volume ? k.mips : k.mips * k.slices;
            static D3D12_PLACED_SUBRESOURCE_FOOTPRINT prints[MIPS * 8];
            static UINT rows[MIPS * 8];
            static UINT64 row_bytes[MIPS * 8];
            UINT64 total = 0;
            ID3D12Device_GetCopyableFootprints(d, &desc, 0, count, 0, prints, rows, row_bytes, &total);
            const UINT64 scratch = (total + 511) / 512 * 512;
            ID3D12Resource *back = buffer(d, D3D12_HEAP_TYPE_READBACK, scratch + SCRATCH, D3D12_RESOURCE_STATE_COPY_DEST);
            uint8_t *model = calloc(1, (size_t)scratch + SCRATCH);
            EXPECT(back && model);
            EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK && ID3D12GraphicsCommandList_Reset(l, a, NULL) == S_OK);
            // The last copy's subresource, slice, box and place, which a run goes on from; its step from slice to slice.
            UINT level = 0, slice = 0, left = 0, top = 0, width = 0, height = 0, pitch = 256, step = 0, run = 0;
            int back_to_front = 0;
            UINT64 from = 0;
            for (UINT copy = 0; copy < COPIES + count; copy++) {
                const int initial = copy < count;   // every subresource once, whole
                UINT depth = 1;
                int fresh = initial;   // a box and a place of its own, not the run's
                if (initial) {
                    level = copy % k.mips, slice = copy / k.mips, left = top = 0;
                } else if (run && (back_to_front ? slice != 0 : slice + 1 < (k.volume ? most(k.slices >> level, 1) : k.slices))) {
                    run--;
                    slice += back_to_front ? -1u : 1u;
                    from += step + (pick(12) == 0 ? 512 : 0);
                } else {
                    level = pick(k.mips);
                    slice = pick(k.volume ? most(k.slices >> level, 1) : k.slices);
                    run = pick(3) ? pick(8) : 0;
                    back_to_front = pick(5) == 0;
                    fresh = 1;
                }
                const UINT across = (most(k.width >> level, 1) + k.block - 1) / k.block, down = (most(k.height >> level, 1) + k.block - 1) / k.block;
                if (initial) {
                    width = across, height = down;
                    depth = k.volume ? most(k.slices >> level, 1) : 1;
                    if (k.volume) slice = 0;
                }
                if (fresh) {
                    if (!initial) {
                        left = pick(3) ? 0 : pick(across), top = pick(3) ? 0 : pick(down);
                        width = pick(3) ? across - left : 1 + pick(across - left), height = pick(3) ? down - top : 1 + pick(down - top);
                    }
                    pitch = 256 * (1 + pick(2));
                    // As far as the rows go, rounded up to a placement; sometimes a gap more.
                    step = (pitch * (height + (pick(4) ? 0 : pick(3))) + 511) / 512 * 512;
                    from = (UINT64)pick(SOURCE / 1024) * 512;
                }
                const UINT64 needs = (UINT64)pitch * height * depth;
                if (from + needs + 512 > SOURCE) from = 0;
                const D3D12_TEXTURE_COPY_LOCATION to = {.pResource = texture, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX,
                                                        .SubresourceIndex = k.volume ? level : level + slice * k.mips};
                const D3D12_TEXTURE_COPY_LOCATION place = {.pResource = source, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                    .PlacedFootprint = {.Offset = from, .Footprint = {k.format, width * k.block, height * k.block, depth, pitch}}};
                ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, left * k.block, top * k.block, k.volume ? slice : 0, &place, NULL);
                const D3D12_PLACED_SUBRESOURCE_FOOTPRINT print = prints[to.SubresourceIndex];
                const UINT64 slice_bytes = (UINT64)print.Footprint.RowPitch * rows[to.SubresourceIndex];
                for (UINT z = 0; z < depth; z++)
                    for (UINT y = 0; y < height; y++)
                        memcpy(model + print.Offset + (k.volume ? slice + z : 0) * slice_bytes + (UINT64)(top + y) * print.Footprint.RowPitch + left * k.bytes,
                               data + from + (UINT64)(z * height + y) * pitch, (size_t)width * k.bytes);
            }
            D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                .Transition = {texture, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE}};
            ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
            for (UINT s = 0; s < count; s++) {
                const D3D12_TEXTURE_COPY_LOCATION to = {.pResource = back, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = prints[s]};
                const D3D12_TEXTURE_COPY_LOCATION sub = {.pResource = texture, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = s};
                ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &sub, NULL);
            }
            // Three evenly spaced slices, then one overwriting rows of the third. Read the same slice twice,
            // change the pitch, go backwards and overwrite a range other than the immediately preceding one.
            ID3D12GraphicsCommandList_CopyBufferRegion(l, back, scratch, source, 0, SCRATCH);
            memcpy(model + scratch, data, SCRATCH);
            static const struct { UINT slice, offset, pitch; } copies[] = {
                {0, 0, 512}, {1, 8192, 512}, {2, 16384, 512}, {3, 16896, 256}, {3, 24576, 256},
                {0, 28672, 512}, {1, 36864, 512}, {4, 40960, 256}, {5, 8192, 256}, {2, 8192, 512},
            };
            for (size_t j = 0; j < sizeof copies / sizeof copies[0]; j++) {
                const UINT layer = copies[j].slice, s = k.volume ? 0 : layer * k.mips, z = k.volume ? layer : 0;
                const UINT64 offset = scratch + copies[j].offset;
                const D3D12_TEXTURE_COPY_LOCATION sub = {.pResource = texture, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = s};
                const D3D12_TEXTURE_COPY_LOCATION to = {.pResource = back, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                    .PlacedFootprint = {.Offset = offset, .Footprint = {k.format, k.width, k.height, 1, copies[j].pitch}}};
                const D3D12_BOX box = {0, 0, z, k.width, k.height, z + 1};
                ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &sub, &box);
                for (UINT y = 0; y < rows[s]; y++)
                    memcpy(model + offset + y * copies[j].pitch,
                           model + prints[s].Offset + (z * rows[s] + y) * prints[s].Footprint.RowPitch, (size_t)row_bytes[s]);
            }
            EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
            ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l);
            fence++;
            EXPECT(ID3D12CommandQueue_Signal(q, f, fence) == S_OK && ID3D12Fence_SetEventOnCompletion(f, fence, NULL) == S_OK);
            const uint8_t *got = NULL;
            EXPECT(ID3D12Resource_Map(back, 0, NULL, (void **)&got) == S_OK);
            for (UINT s = 0; s < count; s++)
                for (UINT z = 0; z < prints[s].Footprint.Depth; z++)
                    for (UINT y = 0; y < rows[s]; y++) {
                        const size_t row = (size_t)prints[s].Offset + ((size_t)z * rows[s] + y) * prints[s].Footprint.RowPitch;
                        if (memcmp(got + row, model + row, (size_t)row_bytes[s])) {
                            fprintf(stderr, "%s, round %d: subresource %u, slice %u, row %u differs\n", k.name, round, s, z, y);
                            return 1;
                        }
                    }
            EXPECT(!memcmp(got + scratch, model + scratch, SCRATCH));
            ID3D12Resource_Unmap(back, 0, NULL);
            ID3D12Resource_Release(back);
            ID3D12Resource_Release(texture);
            free(model);
        }
    printf("d3d12 uploads: ok\n");
    return 0;
}
