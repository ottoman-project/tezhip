// What a real program brought (Godot 4.8's Direct3D 12 driver): a compute stage of
// DXIL Mesa's writer made, with a texture nothing reads and typed loads of R16G16_FLOAT, adding layer 2 of
// one texture array's level 1, scaled, to layer 1 of another's. Both views are array views of one layer,
// which the stage declares as plain textures. The first dispatch's table is set with no descriptor heap
// bound; then ClearState, a DiscardResource of a scratch texture, and a second with the heap bound and other
// constants. The level's three layers are read back.
// Arguments: mesa.cs.dxil and mesa.root.bin (mesa.comp says how they were made).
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

enum { SIDE = 4, LAYERS = 3, PITCH = 256, SLICE = PITCH * SIDE, BOTH = 1, SOURCE = 2 };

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

// Whole numbers of 0 to 2047 as half floats, and back.
static uint16_t half(unsigned value) {
    if (value == 0) return 0;
    unsigned exponent = 0;
    while (value >> (exponent + 1)) ++exponent;
    return (uint16_t)((exponent + 15) << 10 | ((value << (10 - exponent)) & 0x3ff));
}
static double whole(uint16_t bits) {
    if ((bits & 0x7fff) == 0) return 0;
    double value = 1024 + (bits & 0x3ff);
    for (int e = (bits >> 10 & 31) - 25; e > 0; --e) value *= 2;
    for (int e = (bits >> 10 & 31) - 25; e < 0; ++e) value /= 2;
    return bits >> 15 ? -value : value;
}

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 2 * LAYERS * SLICE, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return r;
}

static ID3D12Resource *array(ID3D12Device *d, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 2 * SIDE, .Height = 2 * SIDE,
                                .DepthOrArraySize = LAYERS, .MipLevels = 2, .Format = format, .SampleDesc = {1, 0}, .Flags = flags};
    ID3D12Resource *r = NULL;
    ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return r;
}

static void transition(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}

// Layer `layer` of level 1 as a subresource, and slice `slice` of a buffer.
static D3D12_TEXTURE_COPY_LOCATION level(ID3D12Resource *r, UINT layer) {
    return (D3D12_TEXTURE_COPY_LOCATION){.pResource = r, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 2 * layer + 1};
}
static D3D12_TEXTURE_COPY_LOCATION placed(ID3D12Resource *r, UINT slice, DXGI_FORMAT format) {
    return (D3D12_TEXTURE_COPY_LOCATION){.pResource = r, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                         .PlacedFootprint = {.Offset = slice * SLICE, .Footprint = {format, SIDE, SIDE, 1, PITCH}}};
}

static unsigned first(unsigned layer, unsigned x, unsigned y, unsigned c) { return 1 + 64 * layer + 8 * y + 2 * x + c; }
static unsigned added(unsigned layer, unsigned x, unsigned y, unsigned c) { return 1 + 40 * layer + 4 * y + x + 2 * c; }

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    size_t cs_size = 0, root_size = 0;
    void *cs = read_file(argv[1], &cs_size), *blob = read_file(argv[2], &root_size);
    EXPECT(cs && blob);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_FEATURE_DATA_D3D12_OPTIONS options;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof options) == S_OK);
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {.Format = DXGI_FORMAT_R16G16_FLOAT};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof support) == S_OK);
    if (!options.TypedUAVLoadAdditionalFormats || !(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD)) {
        printf("skipped: no typed loads of R16G16_FLOAT here\n");
        return 0;
    }
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, root_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {cs, cs_size}};
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);

    const DXGI_FORMAT source_format = DXGI_FORMAT_R32G32_FLOAT, both_format = DXGI_FORMAT_R16G16_FLOAT;
    ID3D12Resource *source = array(d, source_format, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *both = array(d, both_format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *scratch = array(d, both_format, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource *upload = buffer(d, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(source && both && scratch && upload && readback);
    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(upload, 0, NULL, (void **)&bytes) == S_OK);
    for (unsigned layer = 0; layer < LAYERS; ++layer)
        for (unsigned y = 0; y < SIDE; ++y)
            for (unsigned x = 0; x < SIDE; ++x)
                for (unsigned c = 0; c < 2; ++c) {
                    const float value = (float)added(layer, x, y, c);
                    const uint16_t bits = half(first(layer, x, y, c));
                    memcpy(bytes + layer * SLICE + y * PITCH + 8 * x + 4 * c, &value, 4);
                    memcpy(bytes + (LAYERS + layer) * SLICE + y * PITCH + 4 * x + 2 * c, &bits, 2);
                }
    ID3D12Resource_Unmap(upload, 0, NULL);

    // The table: the source, the texture nothing reads (a null view), the UAV.
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 3,
                                     .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *heap = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap) == S_OK);
    const UINT increment = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE at = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    D3D12_SHADER_RESOURCE_VIEW_DESC sd = {.Format = source_format, .ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY,
                                          .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
                                          .Texture2DArray = {.MostDetailedMip = 1, .MipLevels = 1, .FirstArraySlice = SOURCE, .ArraySize = 1}};
    ID3D12Device_CreateShaderResourceView(d, source, &sd, at);
    at.ptr += increment;
    ID3D12Device_CreateShaderResourceView(d, NULL, &sd, at);
    at.ptr += increment;
    D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = both_format, .ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY,
                                           .Texture2DArray = {.MipSlice = 1, .FirstArraySlice = BOTH, .ArraySize = 1}};
    ID3D12Device_CreateUnorderedAccessView(d, both, NULL, &ud, at);

    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    for (UINT layer = 0; layer < LAYERS; ++layer) {
        D3D12_TEXTURE_COPY_LOCATION to = level(source, layer), from = placed(upload, layer, source_format);
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
        to = level(both, layer);
        from = placed(upload, LAYERS + layer, both_format);
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    }
    transition(l, source, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(l, both, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const float once[4] = {1, 2, 0, 0}, twice[4] = {2, 1, 0, 0};
    const D3D12_GPU_DESCRIPTOR_HANDLE table = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(heap);
    ID3D12GraphicsCommandList_SetPipelineState(l, pipeline);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(l, 0, 4, once, 0);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 1, table);
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    D3D12_RESOURCE_BARRIER uav = {.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV, .UAV = {both}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &uav);
    ID3D12GraphicsCommandList_ClearState(l, pipeline);
    ID3D12GraphicsCommandList_DiscardResource(l, scratch, NULL);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &heap);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(l, 0, 4, twice, 0);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 1, table);
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    transition(l, both, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    for (UINT layer = 0; layer < LAYERS; ++layer) {
        D3D12_TEXTURE_COPY_LOCATION to = placed(readback, layer, both_format), from = level(both, layer);
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    }
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    int failed = 0;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    for (unsigned layer = 0; layer < LAYERS; ++layer)
        for (unsigned y = 0; y < SIDE; ++y)
            for (unsigned x = 0; x < SIDE; ++x)
                for (unsigned c = 0; c < 2; ++c) {
                    uint16_t bits;
                    memcpy(&bits, bytes + layer * SLICE + y * PITCH + 4 * x + 2 * c, 2);
                    // Both dispatches scale by three in all.
                    const unsigned expected = first(layer, x, y, c) + (layer == BOTH ? 3 * added(SOURCE, x, y, c) : 0);
                    if (whole(bits) != expected) {
                        fprintf(stderr, "layer %u (%u,%u).%u: %g, expected %u\n", layer, x, y, c, whole(bits), expected);
                        failed = 1;
                    }
                }
    ID3D12Resource_Unmap(readback, 0, NULL);
    EXPECT(!failed);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12DescriptorHeap_Release(heap);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(upload);
    ID3D12Resource_Release(scratch);
    ID3D12Resource_Release(both);
    ID3D12Resource_Release(source);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(cs);
    free(blob);
    printf("Mesa's DXIL added one layer to another\n");
    return 0;
}
