// Interface ladders: ID3D12Device1-9 and ID3D12GraphicsCommandList1-7 are the
// device and its lists (a bundle answers the first list interface alone). Through them:
// - Device2's pipeline state stream (root signature, shaders, formats, topology, rasterizer) makes
//   a pipeline that draws;
// - Device4's CreateCommandList1 makes a closed list, which Reset opens;
// - GraphicsCommandList4's render passes: one cleared red that draws green and is kept, one of 4
//   samples cleared blue and resolved at its end into a single-sampled texture;
// - GraphicsCommandList2's WriteBufferImmediate writes two words;
// - Device8's CreateCommittedResource2 and GetResourceAllocationInfo2 take D3D12_RESOURCE_DESC1;
// - Device3's EnqueueMakeResident signals its fence; Device1's SetEventOnMultipleFenceCompletion
//   waits for any or all; Device5's RemoveDevice removes the device.
// Arguments: constants.vs.dxbc and constants.ps.dxbc (a quad strip, its color from root constants).
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdalign.h>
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

static void put(uint8_t *at, uint32_t value) { memcpy(at, &value, 4); }

// One RTS0 part: 8 root constants at b0, visible to the pixel stage.
static size_t root_signature(uint8_t *out) {
    uint8_t part[48];
    put(part + 0, 1);
    put(part + 4, 1);
    put(part + 8, 24);
    put(part + 12, 0);
    put(part + 16, 48);
    put(part + 20, 0);
    put(part + 24, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS);
    put(part + 28, D3D12_SHADER_VISIBILITY_PIXEL);
    put(part + 32, 36);
    put(part + 36, 0);
    put(part + 40, 0);
    put(part + 44, 8);
    size_t total = 32 + 4 + 8 + sizeof part;
    memcpy(out, "DXBC", 4);
    memset(out + 4, 0, 16);
    put(out + 20, 1);
    put(out + 24, (uint32_t)total);
    put(out + 28, 1);
    put(out + 32, 36);
    memcpy(out + 36, "RTS0", 4);
    put(out + 40, sizeof part);
    memcpy(out + 44, part, sizeof part);
    return total;
}

// A pipeline state stream subobject, as d3dx12 lays them out.
#define SUBOBJECT(T)                                                                                           \
    struct {                                                                                                   \
        alignas(void *) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;                                              \
        T value;                                                                                               \
    }

struct graphics_stream {
    SUBOBJECT(ID3D12RootSignature *) root;
    SUBOBJECT(D3D12_SHADER_BYTECODE) vs;
    SUBOBJECT(D3D12_SHADER_BYTECODE) ps;
    SUBOBJECT(struct D3D12_RT_FORMAT_ARRAY) formats;
    SUBOBJECT(D3D12_PRIMITIVE_TOPOLOGY_TYPE) topology;
    SUBOBJECT(D3D12_RASTERIZER_DESC) raster;
};

static ID3D12Resource *texture(ID3D12Device *d, UINT samples, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {samples, 0}, .Flags = flags};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, state, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static int texel_is(const uint8_t *base, float r, float g, float b) {
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const float *t = (const float *)(base + y * PITCH + x * 16);
            if (t[0] != r || t[1] != g || t[2] != b || t[3] != 1) {
                fprintf(stderr, "texel (%d, %d): %g %g %g %g, expected %g %g %g 1\n", x, y, t[0], t[1], t[2], t[3], r, g, b);
                return 0;
            }
        }
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    size_t vs_size = 0, ps_size = 0;
    void *vs = read_file(argv[1], &vs_size), *ps = read_file(argv[2], &ps_size);
    EXPECT(vs && ps);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);

    // Every device version is the device.
    const GUID *devices[] = {&IID_ID3D12Device1, &IID_ID3D12Device2, &IID_ID3D12Device3, &IID_ID3D12Device4, &IID_ID3D12Device5,
                             &IID_ID3D12Device6, &IID_ID3D12Device7, &IID_ID3D12Device8, &IID_ID3D12Device9};
    for (unsigned i = 0; i < sizeof devices / sizeof *devices; ++i) {
        void *same = NULL;
        EXPECT(ID3D12Device_QueryInterface(d, devices[i], &same) == S_OK && same == d);
        ID3D12Device_Release(d);
    }
    ID3D12Device2 *d2 = NULL;
    ID3D12Device4 *d4 = NULL;
    ID3D12Device8 *d8 = NULL;
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device2, (void **)&d2) == S_OK);
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device4, (void **)&d4) == S_OK);
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device8, (void **)&d8) == S_OK);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL, *ba = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_BUNDLE, &IID_ID3D12CommandAllocator, (void **)&ba) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    // A graphics pipeline from a stream.
    uint8_t blob[128];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    struct graphics_stream stream;
    memset(&stream, 0, sizeof stream);
    stream.root.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE;
    stream.root.value = root;
    stream.vs.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS;
    stream.vs.value = (D3D12_SHADER_BYTECODE){vs, vs_size};
    stream.ps.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS;
    stream.ps.value = (D3D12_SHADER_BYTECODE){ps, ps_size};
    stream.formats.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS;
    stream.formats.value.NumRenderTargets = 1;
    stream.formats.value.RTFormats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT;
    stream.topology.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY;
    stream.topology.value = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    stream.raster.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER;
    stream.raster.value = (D3D12_RASTERIZER_DESC){.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE};
    D3D12_PIPELINE_STATE_STREAM_DESC sd = {sizeof stream, &stream};
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(ID3D12Device2_CreatePipelineState(d2, &sd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    // A subobject type twice is refused.
    stream.ps.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS;
    ID3D12PipelineState *refused = NULL;
    EXPECT(ID3D12Device2_CreatePipelineState(d2, &sd, &IID_ID3D12PipelineState, (void **)&refused) == E_INVALIDARG && !refused);

    // Targets, through DESC1 for the readback buffer.
    ID3D12Resource *target = texture(d, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource *ms = texture(d, 4, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource *resolved = texture(d, 1, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_RESOLVE_DEST);
    EXPECT(target && ms && resolved);
    D3D12_HEAP_PROPERTIES readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK}, gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC1 bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 2 * PITCH * H + 256, .Height = 1,
                               .DepthOrArraySize = 1, .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *results = NULL, *words = NULL;
    EXPECT(ID3D12Device8_CreateCommittedResource2(d8, &readback_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                  NULL, &IID_ID3D12Resource, (void **)&results) == S_OK);
    bd.Width = 256;
    EXPECT(ID3D12Device8_CreateCommittedResource2(d8, &gpu, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL, NULL,
                                                  &IID_ID3D12Resource, (void **)&words) == S_OK);
    // Two textures in one allocation, each aligned as it needs.
    D3D12_RESOURCE_DESC1 pair[2] = {{.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 64, .Height = 64, .DepthOrArraySize = 1,
                                     .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}}};
    pair[1] = pair[0];
    D3D12_RESOURCE_ALLOCATION_INFO1 places[2];
    D3D12_RESOURCE_ALLOCATION_INFO whole = ID3D12Device8_GetResourceAllocationInfo2(d8, 0, 2, pair, places);
    EXPECT(whole.SizeInBytes != UINT64_MAX && places[0].Offset == 0 && places[1].Offset >= places[0].SizeInBytes &&
           places[1].Offset % places[1].Alignment == 0 && whole.SizeInBytes >= places[1].Offset + places[1].SizeInBytes);

    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 2};
    ID3D12DescriptorHeap *rtvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[2];
    rtv[0] = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    rtv[1].ptr = rtv[0].ptr + ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ID3D12Device_CreateRenderTargetView(d, target, NULL, rtv[0]);
    ID3D12Device_CreateRenderTargetView(d, ms, NULL, rtv[1]);

    // A list made closed; its later versions are itself; a bundle's are not.
    ID3D12GraphicsCommandList4 *l = NULL;
    EXPECT(ID3D12Device4_CreateCommandList1(d4, 0, qd.Type, D3D12_COMMAND_LIST_FLAG_NONE, &IID_ID3D12GraphicsCommandList4, (void **)&l) == S_OK);
    EXPECT(ID3D12GraphicsCommandList4_Close(l) != S_OK);
    void *same = NULL;
    EXPECT(ID3D12GraphicsCommandList4_QueryInterface(l, &IID_ID3D12GraphicsCommandList7, &same) == S_OK && same == l);
    ID3D12GraphicsCommandList4_Release(l);
    ID3D12GraphicsCommandList *bundle = NULL;
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_BUNDLE, ba, NULL, &IID_ID3D12GraphicsCommandList,
                                          (void **)&bundle) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_QueryInterface(bundle, &IID_ID3D12GraphicsCommandList4, &same) == E_NOINTERFACE);
    ID3D12GraphicsCommandList_Release(bundle);
    EXPECT(ID3D12GraphicsCommandList4_Reset(l, a, pipeline) == S_OK);

    // A render pass cleared red, drawn green, kept.
    D3D12_RENDER_PASS_RENDER_TARGET_DESC pass = {.cpuDescriptor = rtv[0]};
    pass.BeginningAccess.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR;
    pass.BeginningAccess.Clear.ClearValue = (D3D12_CLEAR_VALUE){.Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .Color = {1, 0, 0, 1}};
    pass.EndingAccess.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE;
    ID3D12GraphicsCommandList4_BeginRenderPass(l, 1, &pass, NULL, D3D12_RENDER_PASS_FLAG_NONE);
    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    ID3D12GraphicsCommandList4_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList4_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList4_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList4_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    float green[4] = {0, 1, 0, 0}, one = 1;
    uint32_t constants[8] = {0};
    memcpy(constants, green, sizeof green);
    memcpy(&constants[4], &one, 4);
    ID3D12GraphicsCommandList4_SetGraphicsRoot32BitConstants(l, 0, 8, constants, 0);
    ID3D12GraphicsCommandList4_DrawInstanced(l, 4, 1, 0, 0);
    ID3D12GraphicsCommandList4_EndRenderPass(l);
    // A pass of 4 samples cleared blue, resolved at its end.
    D3D12_RENDER_PASS_ENDING_ACCESS_RESOLVE_SUBRESOURCE_PARAMETERS everything = {0};
    D3D12_RENDER_PASS_RENDER_TARGET_DESC resolving = {.cpuDescriptor = rtv[1]};
    resolving.BeginningAccess.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR;
    resolving.BeginningAccess.Clear.ClearValue = (D3D12_CLEAR_VALUE){.Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .Color = {0, 0, 1, 1}};
    resolving.EndingAccess.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_RESOLVE;
    resolving.EndingAccess.Resolve = (D3D12_RENDER_PASS_ENDING_ACCESS_RESOLVE_PARAMETERS){
        ms, resolved, 1, &everything, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D12_RESOLVE_MODE_AVERAGE, FALSE};
    ID3D12GraphicsCommandList4_BeginRenderPass(l, 1, &resolving, NULL, D3D12_RENDER_PASS_FLAG_NONE);
    ID3D12GraphicsCommandList4_EndRenderPass(l);
    // Two words written immediately.
    D3D12_WRITEBUFFERIMMEDIATE_PARAMETER writes[2] = {{ID3D12Resource_GetGPUVirtualAddress(words) + 8, 0x1111},
                                                      {ID3D12Resource_GetGPUVirtualAddress(words) + 12, 0x2222}};
    ID3D12GraphicsCommandList4_WriteBufferImmediate(l, 2, writes, NULL);

    ID3D12Resource *sources[2] = {target, resolved};
    for (int i = 0; i < 2; ++i) {
        D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                          .Transition = {sources[i], 0, i == 0 ? D3D12_RESOURCE_STATE_RENDER_TARGET : D3D12_RESOURCE_STATE_RESOLVE_DEST,
                                                         D3D12_RESOURCE_STATE_COPY_SOURCE}};
        ID3D12GraphicsCommandList4_ResourceBarrier(l, 1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION to = {.pResource = results, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                          .PlacedFootprint = {(UINT64)i * PITCH * H, {DXGI_FORMAT_R32G32B32A32_FLOAT, W, H, 1, PITCH}}};
        D3D12_TEXTURE_COPY_LOCATION from = {.pResource = sources[i], .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        ID3D12GraphicsCommandList4_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    }
    ID3D12GraphicsCommandList4_CopyBufferRegion(l, results, 2 * PITCH * H, words, 0, 256);
    EXPECT(ID3D12GraphicsCommandList4_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&bytes) == S_OK);
    EXPECT(texel_is(bytes, 0, 1, 0));
    EXPECT(texel_is(bytes + PITCH * H, 0, 0, 1));
    uint32_t written[2];
    memcpy(written, bytes + 2 * PITCH * H + 8, 8);
    EXPECT(written[0] == 0x1111 && written[1] == 0x2222);
    ID3D12Resource_Unmap(results, 0, NULL);

    // Residency is immediate; waits for several fences.
    ID3D12Device3 *d3 = NULL;
    ID3D12Device1 *d1 = NULL;
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device3, (void **)&d3) == S_OK);
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device1, (void **)&d1) == S_OK);
    ID3D12Fence *g = NULL;
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&g) == S_OK);
    ID3D12Pageable *resident[] = {(ID3D12Pageable *)target};
    EXPECT(ID3D12Device3_EnqueueMakeResident(d3, D3D12_RESIDENCY_FLAG_NONE, 1, resident, g, 5) == S_OK && ID3D12Fence_GetCompletedValue(g) == 5);
    ID3D12Fence *both[2] = {f, g};
    UINT64 reached[2] = {1, 5}, any[2] = {1, 99};
    EXPECT(ID3D12Device1_SetEventOnMultipleFenceCompletion(d1, both, reached, 2, D3D12_MULTIPLE_FENCE_WAIT_FLAG_ALL, NULL) == S_OK);
    EXPECT(ID3D12Device1_SetEventOnMultipleFenceCompletion(d1, both, any, 2, D3D12_MULTIPLE_FENCE_WAIT_FLAG_ANY, NULL) == S_OK);

    // RemoveDevice removes it.
    ID3D12Device5 *d5 = NULL;
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device5, (void **)&d5) == S_OK);
    ID3D12Device5_RemoveDevice(d5);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == DXGI_ERROR_DEVICE_REMOVED);
    EXPECT(ID3D12Fence_GetCompletedValue(f) == UINT64_MAX);

    ID3D12Device5_Release(d5);
    ID3D12Device3_Release(d3);
    ID3D12Device1_Release(d1);
    ID3D12Fence_Release(g);
    ID3D12GraphicsCommandList4_Release(l);
    ID3D12CommandAllocator_Release(ba);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12Resource_Release(words);
    ID3D12Resource_Release(results);
    ID3D12Resource_Release(resolved);
    ID3D12Resource_Release(ms);
    ID3D12Resource_Release(target);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    ID3D12Device8_Release(d8);
    ID3D12Device4_Release(d4);
    ID3D12Device2_Release(d2);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(vs);
    free(ps);
    printf("d3d12 interfaces: ok\n");
    return 0;
}
