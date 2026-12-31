// New committed textures read as zeros, though their memory held another texture's sevens: every
// subresource of a render target, a plain texture, an array with levels, a volume with levels, a block-compressed array
// with levels and a depth target, on Metal. With D3D12_HEAP_FLAG_CREATE_NOT_ZEROED the old contents show, and the
// test asks that they do for every shape but the block-compressed one, which this test therefore does not prove.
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
            return -1;                                                                                         \
        }                                                                                                      \
    } while (0)
enum { READBACK = 8 << 20, ROUNDS = 5 };

static ID3D12Device *d;
static ID3D12CommandQueue *q;
static ID3D12Fence *f;
static UINT64 fenced;
static ID3D12CommandAllocator *a;
static ID3D12GraphicsCommandList *l;
static ID3D12Resource *readback;
static D3D12_CPU_DESCRIPTOR_HANDLE rtv;

static ID3D12Resource *make(const D3D12_RESOURCE_DESC *desc, D3D12_HEAP_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    ID3D12Resource *r = NULL;
    ID3D12Device_CreateCommittedResource(d, &heap, flags, desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return r;
}
static int run(void) {
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, ++fenced) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, fenced, NULL) == S_OK);
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK && ID3D12GraphicsCommandList_Reset(l, a, NULL) == S_OK);
    return 0;
}

// Fills a texture of memory with sevens and frees it.
static int soil(void) {
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 512, .Height = 512, .DepthOrArraySize = 1,
                                .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {1, 0},
                                .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *r = make(&desc, D3D12_HEAP_FLAG_NONE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    EXPECT(r);
    const float sevens[4] = {7, 7, 7, 7};
    ID3D12Device_CreateRenderTargetView(d, r, NULL, rtv);
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, sevens, 0, NULL);
    EXPECT(!run());
    ID3D12Resource_Release(r);
    return 0;
}

// Fills a texture as `desc` describes (one layer's levels at a time) with sevens from a buffer and frees it: block-compressed
// textures take only one another's memory.
static int soil_as(const D3D12_RESOURCE_DESC *desc) {
    ID3D12Resource *r = make(desc, D3D12_HEAP_FLAG_CREATE_NOT_ZEROED, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_UPLOAD};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = READBACK, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *sevens = NULL;
    void *mapped = NULL;
    EXPECT(r && ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                                     &IID_ID3D12Resource, (void **)&sevens) == S_OK);
    EXPECT(ID3D12Resource_Map(sevens, 0, NULL, &mapped) == S_OK);
    memset(mapped, 7, READBACK);
    ID3D12Resource_Unmap(sevens, 0, NULL);
    for (UINT k = 0; k < (UINT)desc->MipLevels * desc->DepthOrArraySize; k++) {
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT place;
        ID3D12Device_GetCopyableFootprints(d, desc, k, 1, 0, &place, NULL, NULL, NULL);
        D3D12_TEXTURE_COPY_LOCATION to = {.pResource = r, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = k};
        D3D12_TEXTURE_COPY_LOCATION from = {.pResource = sevens, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = place};
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    }
    EXPECT(!run());
    ID3D12Resource_Release(sevens);
    ID3D12Resource_Release(r);
    return 0;
}

// How many bytes of a new texture's subresources are not zero.
static int soiled(const D3D12_RESOURCE_DESC *desc, D3D12_HEAP_FLAGS flags) {
    EXPECT(!(desc->Format == DXGI_FORMAT_BC3_UNORM ? soil_as(desc) : soil()));
    ID3D12Resource *r = make(desc, flags, D3D12_RESOURCE_STATE_COPY_SOURCE);
    EXPECT(r);
    const UINT count = desc->MipLevels * (desc->Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? 1 : desc->DepthOrArraySize);
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT places[32];
    UINT rows[32];
    UINT64 sizes[32], total = 0;
    ID3D12Device_GetCopyableFootprints(d, desc, 0, count, 0, places, rows, sizes, &total);
    EXPECT(count <= 32 && total <= READBACK);
    void *mapped = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, &mapped) == S_OK);
    memset(mapped, 0, READBACK);
    for (UINT k = 0; k < count; k++) {
        D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = places[k]};
        D3D12_TEXTURE_COPY_LOCATION from = {.pResource = r, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = k};
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    }
    EXPECT(!run());
    int bad = 0;
    for (UINT64 k = 0; k < total; k++) bad += ((const unsigned char *)mapped)[k] != 0;
    ID3D12Resource_Unmap(readback, 0, NULL);
    ID3D12Resource_Release(r);
    return bad;
}

int main(void) {
    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *rtvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    D3D12_HEAP_PROPERTIES rh = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC rd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = READBACK, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    EXPECT(ID3D12Device_CreateCommittedResource(d, &rh, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&readback) == S_OK);

    const struct { const char *name; D3D12_RESOURCE_DIMENSION dimension; UINT side, layers, mips; DXGI_FORMAT format; D3D12_RESOURCE_FLAGS flags; } shapes[] = {
        {"render target", D3D12_RESOURCE_DIMENSION_TEXTURE2D, 512, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET},
        {"plain texture", D3D12_RESOURCE_DIMENSION_TEXTURE2D, 512, 1, 1, DXGI_FORMAT_R32G32B32A32_UINT, D3D12_RESOURCE_FLAG_NONE},
        {"array with levels", D3D12_RESOURCE_DIMENSION_TEXTURE2D, 256, 6, 5, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE},
        {"volume with levels", D3D12_RESOURCE_DIMENSION_TEXTURE3D, 64, 32, 4, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_NONE},
        {"block-compressed array", D3D12_RESOURCE_DIMENSION_TEXTURE2D, 512, 14, 2, DXGI_FORMAT_BC3_UNORM, D3D12_RESOURCE_FLAG_NONE},
        {"depth target", D3D12_RESOURCE_DIMENSION_TEXTURE2D, 1024, 1, 1, DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL},
    };
    int wrong = 0, shown = 0;
    for (size_t s = 0; s < sizeof shapes / sizeof shapes[0]; s++) {
        D3D12_RESOURCE_DESC desc = {.Dimension = shapes[s].dimension, .Width = shapes[s].side, .Height = shapes[s].side,
                                    .DepthOrArraySize = (UINT16)shapes[s].layers, .MipLevels = (UINT16)shapes[s].mips, .Format = shapes[s].format,
                                    .SampleDesc = {1, 0}, .Flags = shapes[s].flags};
        int zeroed = 0, control = 0;
        for (int k = 0; k < ROUNDS; k++) {
            const int bad = soiled(&desc, D3D12_HEAP_FLAG_NONE), old = soiled(&desc, D3D12_HEAP_FLAG_CREATE_NOT_ZEROED);
            EXPECT(bad >= 0 && old >= 0);
            zeroed += bad != 0;
            control += old != 0;
        }
        printf("zeroed: %s: %d of %d soiled, %d with CREATE_NOT_ZEROED\n", shapes[s].name, zeroed, ROUNDS, control);
        wrong += zeroed;
        shown += control != 0;
    }
    EXPECT(wrong == 0);
    // Every shape but the block-compressed one, whose recycled memory reads as zeros here with or without the clear.
    EXPECT(shown >= (int)(sizeof shapes / sizeof shapes[0]) - 1);
    printf("zeroed: ok\n");
    return 0;
}
