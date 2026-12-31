// D3D12 frontend features, which DirectX-Graphics-Samples' D3D12
// samples need:
// - D3D12CreateDevice makes the device through any of its interfaces (Device2, Device10);
// - root signatures serialized by Tezhip (1.0, and 1.1 through the versioned call) make root
//   signatures; their deserializers give each version, 1.0's tables read at 1.1 with
//   DESCRIPTORS_VOLATILE | DATA_VOLATILE; overlapping registers are refused with an error blob;
// - fences may be made shared (only their handles are refused); other flags are unsupported;
// - CheckFeatureSupport answers OPTIONS9 to OPTIONS21 (enhanced barriers, a sampler heap of 2,048,
//   ExecuteIndirect tier 1.0), at their sizes alone;
// - Device10 makes resources in layouts (a buffer's layout must be UNDEFINED; castable formats are
//   refused); GraphicsCommandList8 sets front and back stencil references;
// - root constants set before SetDescriptorHeaps stay set (a quad drawn after it takes them);
// - enhanced barriers move a target to COPY_SOURCE for its copy; a video layout puts the list in
//   error;
// - DXGIDeclareAdapterRemovalSupport answers S_OK once, then DXGI_ERROR_ALREADY_EXISTS.
// Arguments: constants.vs.dxbc and constants.ps.dxbc (a quad strip, its color from root constants).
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

enum { W = 4, H = 4, PITCH = 256 };
// winerror.h's, which Tezhip's header leaves out.
#define DXGI_ERROR_ALREADY_EXISTS ((HRESULT)0x887A0036)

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

// The feature sizes of OPTIONS9 to OPTIONS21 (DirectX-Headers' structures).
static const struct { D3D12_FEATURE feature; UINT size; } later[] = {
    {D3D12_FEATURE_D3D12_OPTIONS9, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS9)},
    {D3D12_FEATURE_D3D12_OPTIONS10, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS10)},
    {D3D12_FEATURE_D3D12_OPTIONS11, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS11)},
    {D3D12_FEATURE_D3D12_OPTIONS12, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS12)},
    {D3D12_FEATURE_D3D12_OPTIONS13, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS13)},
    {D3D12_FEATURE_D3D12_OPTIONS14, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS14)},
    {D3D12_FEATURE_D3D12_OPTIONS15, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS15)},
    {D3D12_FEATURE_D3D12_OPTIONS16, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS16)},
    {D3D12_FEATURE_D3D12_OPTIONS17, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS17)},
    {D3D12_FEATURE_D3D12_OPTIONS18, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS18)},
    {D3D12_FEATURE_D3D12_OPTIONS19, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS19)},
    {D3D12_FEATURE_D3D12_OPTIONS20, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS20)},
    {D3D12_FEATURE_D3D12_OPTIONS21, sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS21)},
};

// A separate DXGI factory must see a D3D12 heap in the same process. Opt in on discrete
// Vulkan hosts whose memory budget extension tracks device allocations and frees promptly.
static int local_usage(ID3D12Device *d) {
    IDXGIFactory4 *factory = NULL;
    IDXGIAdapter3 *adapter = NULL;
    EXPECT(CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&factory) == S_OK);
    EXPECT(factory->lpVtbl->EnumAdapterByLuid(factory, ID3D12Device_GetAdapterLuid(d), &IID_IDXGIAdapter3, (void **)&adapter) == S_OK);
    factory->lpVtbl->Release(factory);
    const DXGI_MEMORY_SEGMENT_GROUP group = DXGI_MEMORY_SEGMENT_GROUP_LOCAL;
    DXGI_QUERY_VIDEO_MEMORY_INFO before, during, after;
    EXPECT(adapter->lpVtbl->QueryVideoMemoryInfo(adapter, 0, group, &before) == S_OK);
    D3D12_HEAP_DESC desc = {.SizeInBytes = 64u << 20, .Properties = {.Type = D3D12_HEAP_TYPE_DEFAULT},
                            .Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES};
    ID3D12Heap *heap = NULL;
    EXPECT(ID3D12Device_CreateHeap(d, &desc, &IID_ID3D12Heap, (void **)&heap) == S_OK);
    EXPECT(adapter->lpVtbl->QueryVideoMemoryInfo(adapter, 0, group, &during) == S_OK);
    ID3D12Heap_Release(heap);
    EXPECT(adapter->lpVtbl->QueryVideoMemoryInfo(adapter, 0, group, &after) == S_OK);
    DXGI_ADAPTER_DESC2 info;
    EXPECT(adapter->lpVtbl->GetDesc2(adapter, &info) == S_OK);
    adapter->lpVtbl->Release(adapter);
    printf("DXGI local usage in MiB: %llu, %llu, %llu\n", (unsigned long long)(before.CurrentUsage >> 20),
           (unsigned long long)(during.CurrentUsage >> 20), (unsigned long long)(after.CurrentUsage >> 20));
    EXPECT(during.CurrentUsage >= before.CurrentUsage + desc.SizeInBytes);
    EXPECT(during.CurrentUsage >= after.CurrentUsage + desc.SizeInBytes);
    EXPECT(before.Budget == during.Budget && after.Budget == before.Budget);
    EXPECT(before.Budget && before.Budget <= info.DedicatedVideoMemory);
    printf("DXGI budget in MiB: %llu of %llu\n", (unsigned long long)(before.Budget >> 20),
           (unsigned long long)(info.DedicatedVideoMemory >> 20));
    if (getenv("TEZHIP_EXPECT_RESERVED_VRAM")) EXPECT(before.Budget < info.DedicatedVideoMemory);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    size_t vs_size = 0, ps_size = 0;
    void *vs = read_file(argv[1], &vs_size), *ps = read_file(argv[2], &ps_size);
    EXPECT(vs && ps);

    // The device, through Device2; Device10 is the same object.
    ID3D12Device2 *d2 = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device2, (void **)&d2) == S_OK && d2);
    ID3D12Device *d = NULL;
    ID3D12Device10 *d10 = NULL;
    EXPECT(ID3D12Device2_QueryInterface(d2, &IID_ID3D12Device, (void **)&d) == S_OK && (void *)d == (void *)d2);
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device10, (void **)&d10) == S_OK && (void *)d10 == (void *)d);
    if (getenv("TEZHIP_EXPECT_LOCAL_USAGE")) EXPECT(!local_usage(d));

    // Root signatures: 8 root constants at b0 for the pixel stage, serialized at 1.0.
    D3D12_ROOT_PARAMETER constants = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS,
                                      .Constants = {.ShaderRegister = 0, .RegisterSpace = 0, .Num32BitValues = 8},
                                      .ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL};
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 1, .pParameters = &constants};
    ID3DBlob *blob = NULL, *error = (ID3DBlob *)1;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, &error) == S_OK && blob && !error);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                            &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    // 1.0 through D3D12SerializeRootSignature alone.
    ID3DBlob *refused = (ID3DBlob *)1;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_1, &refused, NULL) == E_INVALIDARG && refused == (ID3DBlob *)1);
    // Two parameters at b0 for one stage overlap: refused, with a message.
    D3D12_ROOT_PARAMETER twice[2] = {constants, constants};
    D3D12_ROOT_SIGNATURE_DESC overlapping = {.NumParameters = 2, .pParameters = twice};
    refused = NULL;
    error = NULL;
    EXPECT(D3D12SerializeRootSignature(&overlapping, D3D_ROOT_SIGNATURE_VERSION_1_0, &refused, &error) == E_INVALIDARG && !refused &&
           error && ID3D10Blob_GetBufferSize(error) > 1);
    ID3D10Blob_Release(error);
    // A 1.0 table of SRVs, deserialized at 1.1: its range flags are 1.0's meaning.
    D3D12_DESCRIPTOR_RANGE range = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 3, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    D3D12_ROOT_PARAMETER table = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
                                  .DescriptorTable = {1, &range}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL};
    D3D12_ROOT_SIGNATURE_DESC td = {.NumParameters = 1, .pParameters = &table};
    ID3DBlob *table_blob = NULL;
    EXPECT(D3D12SerializeRootSignature(&td, D3D_ROOT_SIGNATURE_VERSION_1_0, &table_blob, NULL) == S_OK);
    ID3D12VersionedRootSignatureDeserializer *versioned = NULL;
    EXPECT(D3D12CreateVersionedRootSignatureDeserializer(ID3D10Blob_GetBufferPointer(table_blob), ID3D10Blob_GetBufferSize(table_blob),
                                                         &IID_ID3D12VersionedRootSignatureDeserializer, (void **)&versioned) == S_OK);
    const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *at = NULL;
    EXPECT(ID3D12VersionedRootSignatureDeserializer_GetRootSignatureDescAtVersion(versioned, D3D_ROOT_SIGNATURE_VERSION_1_1, &at) == S_OK);
    EXPECT(at->Version == D3D_ROOT_SIGNATURE_VERSION_1_1 && at->Desc_1_1.NumParameters == 1);
    const D3D12_DESCRIPTOR_RANGE1 *range1 = at->Desc_1_1.pParameters[0].DescriptorTable.pDescriptorRanges;
    EXPECT(range1->NumDescriptors == 2 && range1->BaseShaderRegister == 3 &&
           range1->OffsetInDescriptorsFromTableStart == D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND &&
           range1->Flags == (D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE));
    EXPECT(ID3D12VersionedRootSignatureDeserializer_GetUnconvertedRootSignatureDesc(versioned)->Version == D3D_ROOT_SIGNATURE_VERSION_1_0);
    EXPECT(ID3D12VersionedRootSignatureDeserializer_GetRootSignatureDescAtVersion(versioned, (D3D_ROOT_SIGNATURE_VERSION)4, &at) ==
           E_INVALIDARG);
    EXPECT(ID3D12VersionedRootSignatureDeserializer_Release(versioned) == 0);
    // The same table through the versioned call at 1.1 makes a root signature too.
    D3D12_DESCRIPTOR_RANGE1 range11 = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 3, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_STATIC,
                                       D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
    D3D12_ROOT_PARAMETER1 table11 = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, .DescriptorTable = {1, &range11},
                                     .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL};
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC vd = {.Version = D3D_ROOT_SIGNATURE_VERSION_1_1,
                                              .Desc_1_1 = {.NumParameters = 1, .pParameters = &table11}};
    ID3DBlob *blob11 = NULL;
    ID3D12RootSignature *root11 = NULL;
    EXPECT(D3D12SerializeVersionedRootSignature(&vd, &blob11, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob11), ID3D10Blob_GetBufferSize(blob11),
                                            &IID_ID3D12RootSignature, (void **)&root11) == S_OK);
    ID3D12RootSignature_Release(root11);
    ID3D10Blob_Release(blob11);
    ID3D10Blob_Release(table_blob);

    // Fences: shared ones are made and give NT handles (tests/d3d12/shared_fences.c); across adapters they are not.
    ID3D12Fence *shared = NULL, *f = NULL;
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_SHARED, &IID_ID3D12Fence, (void **)&shared) == S_OK);
    HANDLE handle = NULL;
    EXPECT(ID3D12Device_CreateSharedHandle(d, (ID3D12DeviceChild *)shared, NULL, 0x10000000, NULL, &handle) == S_OK && handle);
    ID3D12Fence_Release(shared);
    shared = NULL;
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER, &IID_ID3D12Fence, (void **)&shared) ==
           DXGI_ERROR_UNSUPPORTED && !shared);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    // OPTIONS9 to OPTIONS21, at their sizes alone.
    for (unsigned i = 0; i < sizeof later / sizeof *later; ++i) {
        uint8_t data[64];
        memset(data, 0xcd, sizeof data);
        EXPECT(ID3D12Device_CheckFeatureSupport(d, later[i].feature, data, later[i].size) == S_OK);
        EXPECT(ID3D12Device_CheckFeatureSupport(d, later[i].feature, data, later[i].size + 4) == E_INVALIDARG);
    }
    D3D12_FEATURE_DATA_D3D12_OPTIONS12 o12;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS12, &o12, sizeof o12) == S_OK);
    EXPECT(o12.EnhancedBarriersSupported && !o12.RelaxedFormatCastingSupported);
    D3D12_FEATURE_DATA_D3D12_OPTIONS19 o19;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS19, &o19, sizeof o19) == S_OK);
    EXPECT(o19.MaxSamplerDescriptorHeapSize == 2048 && o19.MaxViewDescriptorHeapSize >= 16384);
    // On hosts with sufficient capacity check both native heaps and mutable sets.
    if (getenv("TEZHIP_EXPECT_MILLION_VIEWS")) EXPECT(o19.MaxViewDescriptorHeapSize == 1000000);
    D3D12_DESCRIPTOR_HEAP_DESC most = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = o19.MaxViewDescriptorHeapSize,
                                       .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *large = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &most, &IID_ID3D12DescriptorHeap, (void **)&large) == S_OK);
    ID3D12DescriptorHeap_Release(large);
    most.NumDescriptors = 1000001;
    large = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &most, &IID_ID3D12DescriptorHeap, (void **)&large) == E_INVALIDARG && !large);
    D3D12_FEATURE_DATA_D3D12_OPTIONS21 o21;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS21, &o21, sizeof o21) == S_OK);
    EXPECT(o21.ExecuteIndirectTier == D3D12_EXECUTE_INDIRECT_TIER_1_0 && o21.WorkGraphsTier == D3D12_WORK_GRAPHS_TIER_NOT_SUPPORTED);

    // Resources in layouts: the target in RENDER_TARGET, the readback buffer UNDEFINED.
    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC1 texture_desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H,
                                         .DepthOrArraySize = 1, .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                         .SampleDesc = {1, 0}, .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    D3D12_RESOURCE_DESC1 buffer_desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = PITCH * H, .Height = 1,
                                        .DepthOrArraySize = 1, .MipLevels = 1, .SampleDesc = {1, 0},
                                        .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *target = NULL, *results = NULL, *wrong = NULL;
    EXPECT(ID3D12Device10_CreateCommittedResource3(d10, &gpu, D3D12_HEAP_FLAG_NONE, &texture_desc, D3D12_BARRIER_LAYOUT_RENDER_TARGET,
                                                   NULL, NULL, 0, NULL, &IID_ID3D12Resource, (void **)&target) == S_OK);
    EXPECT(ID3D12Device10_CreateCommittedResource3(d10, &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_BARRIER_LAYOUT_UNDEFINED,
                                                   NULL, NULL, 0, NULL, &IID_ID3D12Resource, (void **)&results) == S_OK);
    EXPECT(ID3D12Device10_CreateCommittedResource3(d10, &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_BARRIER_LAYOUT_COMMON,
                                                   NULL, NULL, 0, NULL, &IID_ID3D12Resource, (void **)&wrong) == E_INVALIDARG && !wrong);
    DXGI_FORMAT castable = DXGI_FORMAT_R32G32B32A32_UINT;
    EXPECT(ID3D12Device10_CreateCommittedResource3(d10, &gpu, D3D12_HEAP_FLAG_NONE, &texture_desc, D3D12_BARRIER_LAYOUT_RENDER_TARGET,
                                                   NULL, NULL, 1, &castable, &IID_ID3D12Resource, (void **)&wrong) == E_INVALIDARG && !wrong);

    // The pipeline and the draw's objects.
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {
        .pRootSignature = root, .VS = {vs, vs_size}, .PS = {ps, ps_size}, .SampleMask = UINT32_MAX,
        .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE},
        .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, .NumRenderTargets = 1,
        .RTVFormats = {DXGI_FORMAT_R32G32B32A32_FLOAT}, .SampleDesc = {1, 0}};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *list = NULL;
    ID3D12GraphicsCommandList8 *l = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&list) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_QueryInterface(list, &IID_ID3D12GraphicsCommandList8, (void **)&l) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    D3D12_DESCRIPTOR_HEAP_DESC view_desc = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 1,
                                            .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *rtvs = NULL, *views = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &rtv_desc, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &view_desc, &IID_ID3D12DescriptorHeap, (void **)&views) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    ID3D12Device_CreateRenderTargetView(d, target, NULL, rtv);

    // Root constants set, then the heaps, then the draw: the constants stay.
    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    ID3D12GraphicsCommandList8_SetGraphicsRootSignature(l, root);
    const float color[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    uint32_t words[8] = {0};
    memcpy(words, color, sizeof color);
    memcpy(&words[4], &color[3], 4);
    ID3D12GraphicsCommandList8_SetGraphicsRoot32BitConstants(l, 0, 8, words, 0);
    ID3D12GraphicsCommandList8_SetDescriptorHeaps(l, 1, &views);
    ID3D12GraphicsCommandList8_OMSetFrontAndBackStencilRef(l, 1, 1);
    ID3D12GraphicsCommandList8_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList8_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList8_OMSetRenderTargets(l, 1, &rtv, FALSE, NULL);
    ID3D12GraphicsCommandList8_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D12GraphicsCommandList8_DrawInstanced(l, 4, 1, 0, 0);
    // An enhanced barrier moves the target to COPY_SOURCE for its copy.
    D3D12_TEXTURE_BARRIER to_copy = {
        .SyncBefore = D3D12_BARRIER_SYNC_RENDER_TARGET, .SyncAfter = D3D12_BARRIER_SYNC_COPY,
        .AccessBefore = D3D12_BARRIER_ACCESS_RENDER_TARGET, .AccessAfter = D3D12_BARRIER_ACCESS_COPY_SOURCE,
        .LayoutBefore = D3D12_BARRIER_LAYOUT_RENDER_TARGET, .LayoutAfter = D3D12_BARRIER_LAYOUT_COPY_SOURCE,
        .pResource = target, .Subresources = {0xffffffff, 0, 0, 0, 0, 0}};
    D3D12_GLOBAL_BARRIER everything = {.SyncBefore = D3D12_BARRIER_SYNC_ALL, .SyncAfter = D3D12_BARRIER_SYNC_ALL,
                                       .AccessBefore = D3D12_BARRIER_ACCESS_COMMON, .AccessAfter = D3D12_BARRIER_ACCESS_COMMON};
    D3D12_BARRIER_GROUP groups[2] = {{.Type = D3D12_BARRIER_TYPE_TEXTURE, .NumBarriers = 1, .pTextureBarriers = &to_copy},
                                     {.Type = D3D12_BARRIER_TYPE_GLOBAL, .NumBarriers = 1, .pGlobalBarriers = &everything}};
    ID3D12GraphicsCommandList8_Barrier(l, 2, groups);
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = target, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = results, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                      .PlacedFootprint = {0, {DXGI_FORMAT_R32G32B32A32_FLOAT, W, H, 1, PITCH}}};
    ID3D12GraphicsCommandList8_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    EXPECT(ID3D12GraphicsCommandList8_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&bytes) == S_OK);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const float *t = (const float *)(bytes + y * PITCH + x * 16);
            if (t[0] != color[0] || t[1] != color[1] || t[2] != color[2] || t[3] != color[3]) {
                fprintf(stderr, "texel (%d, %d): %g %g %g %g\n", x, y, t[0], t[1], t[2], t[3]);
                return 1;
            }
        }
    ID3D12Resource_Unmap(results, 0, NULL);

    // A video layout is not offered: the list is in error.
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
    EXPECT(ID3D12GraphicsCommandList8_Reset(l, a, NULL) == S_OK);
    to_copy.LayoutBefore = D3D12_BARRIER_LAYOUT_COPY_SOURCE;
    to_copy.LayoutAfter = D3D12_BARRIER_LAYOUT_VIDEO_DECODE_READ;
    ID3D12GraphicsCommandList8_Barrier(l, 1, groups);
    EXPECT(ID3D12GraphicsCommandList8_Close(l) == E_INVALIDARG);

    // DXGI's declaration of removal support, once.
    EXPECT(DXGIDeclareAdapterRemovalSupport() == S_OK);
    EXPECT(DXGIDeclareAdapterRemovalSupport() == DXGI_ERROR_ALREADY_EXISTS);

    ID3D12GraphicsCommandList8_Release(l);
    ID3D12GraphicsCommandList_Release(list);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    ID3D12DescriptorHeap_Release(views);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12PipelineState_Release(pipeline);
    ID3D12Resource_Release(results);
    ID3D12Resource_Release(target);
    ID3D12Fence_Release(f);
    ID3D12RootSignature_Release(root);
    ID3D10Blob_Release(blob);
    ID3D12Device10_Release(d10);
    ID3D12Device_Release(d);
    EXPECT(ID3D12Device2_Release(d2) == 0);
    free(vs);
    free(ps);
    printf("d3d12 features: ok\n");
    return 0;
}
