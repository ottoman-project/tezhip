// A pixel stage's stencil reference (SV_StencilRef; OPTIONS' PSSpecifiedStencilRefSupported) on Metal,
// over a 4 x 4 D32_FLOAT_S8X24_UINT target: a pass writing 0xa5 on the left half and 0x5a on the right through the stencil
// op REPLACE (the command list's reference 1, which the shader's replaces), then passes testing EQUAL 0xa5 and EQUAL 0x5a
// drawing green on exactly their halves. Host Vulkan answers the option with 0. Arguments: stencil_ref.vs.dxil,
// stencil_ref.ps_ref.dxil and stencil_ref.ps_green.dxil (tests/d3d12/stencil_ref_dxil.py).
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

enum { SIDE = 4 };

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

// A DXBC container holding one RTS0 part with no parameters.
static size_t root_signature(uint8_t *out) {
    uint8_t part[24];
    put(part + 0, 1);
    put(part + 4, 0);
    put(part + 8, 24);
    put(part + 12, 0);
    put(part + 16, 24);
    put(part + 20, 0);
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

static ID3D12Device *d;
static ID3D12CommandQueue *q;
static ID3D12Fence *f;
static UINT64 fenced;

static int finish(ID3D12GraphicsCommandList *l) {
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, ++fenced) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, fenced, NULL) == S_OK);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    size_t sizes[3];
    void *codes[3];
    for (int k = 0; k < 3; k++) EXPECT((codes[k] = read_file(argv[1 + k], &sizes[k])));
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    int metal = !target || !strcmp(target, "metal");
    EXPECT(D3D12CreateDevice(NULL, metal ? D3D_FEATURE_LEVEL_11_0 : TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_FEATURE_DATA_D3D12_OPTIONS options;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof options) == S_OK);
    EXPECT(!metal || options.PSSpecifiedStencilRefSupported);
    if (!options.PSSpecifiedStencilRefSupported) {
        EXPECT(ID3D12Device_Release(d) == 0);
        printf("stencil_ref: none on this host Vulkan\n");
        return 0;
    }

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    uint8_t blob[128];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);

    // Three pipelines: the references written (REPLACE), and green where the stencil is equal (KEEP).
    ID3D12PipelineState *write = NULL, *test = NULL;
    for (int k = 0; k < 2; k++) {
        D3D12_DEPTH_STENCILOP_DESC face = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
                                           k == 0 ? D3D12_STENCIL_OP_REPLACE : D3D12_STENCIL_OP_KEEP,
                                           k == 0 ? D3D12_COMPARISON_FUNC_ALWAYS : D3D12_COMPARISON_FUNC_EQUAL};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root,
                                                 .VS = {codes[0], sizes[0]},
                                                 .PS = {codes[k == 0 ? 1 : 2], sizes[k == 0 ? 1 : 2]},
                                                 .BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL,
                                                 .SampleMask = UINT32_MAX,
                                                 .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE,
                                                                     .DepthClipEnable = TRUE},
                                                 .DepthStencilState = {.DepthEnable = FALSE, .StencilEnable = TRUE, .StencilReadMask = 0xff,
                                                                       .StencilWriteMask = 0xff, .FrontFace = face, .BackFace = face},
                                                 .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
                                                 .NumRenderTargets = 1,
                                                 .RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM,
                                                 .DSVFormat = DXGI_FORMAT_D32_FLOAT_S8X24_UINT,
                                                 .SampleDesc = {1, 0}};
        EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)(k == 0 ? &write : &test)) == S_OK);
    }

    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIDE, .Height = SIDE, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *rt = NULL, *ds = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&rt) == S_OK);
    D3D12_RESOURCE_DESC dd = td;
    dd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    dd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &dd, D3D12_RESOURCE_STATE_DEPTH_WRITE, NULL,
                                                &IID_ID3D12Resource, (void **)&ds) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC rhd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    D3D12_DESCRIPTOR_HEAP_DESC dhd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *rtvs = NULL, *dsvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &rhd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &dhd, &IID_ID3D12DescriptorHeap, (void **)&dsvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(dsvs);
    ID3D12Device_CreateRenderTargetView(d, rt, NULL, rtv);
    ID3D12Device_CreateDepthStencilView(d, ds, NULL, dsv);
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
    UINT64 total = 0;
    ID3D12Device_GetCopyableFootprints(d, &td, 0, 1, 0, &fp, NULL, NULL, &total);
    D3D12_HEAP_PROPERTIES readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = total, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *readback = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&readback) == S_OK);
    ID3D12CommandAllocator *a = NULL;
    EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);

    D3D12_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    D3D12_RECT scissor = {0, 0, SIDE, SIDE};
    const float black[4] = {0, 0, 0, 0};
    // Pass 0 writes the references; passes 1 and 2 test 0xa5 and 0x5a. Each reads back the green texels of each half.
    int halves[3][2];
    const unsigned references[3] = {1, 0xa5, 0x5a};
    for (int pass = 0; pass < 3; pass++) {
        ID3D12GraphicsCommandList *l = NULL;
        EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
        EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, a, pass == 0 ? write : test,
                                              &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
        if (pass == 0) ID3D12GraphicsCommandList_ClearDepthStencilView(l, dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, NULL);
        ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, black, 0, NULL);
        ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv, FALSE, &dsv);
        ID3D12GraphicsCommandList_OMSetStencilRef(l, references[pass]);
        ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
        ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
        ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
        ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D12GraphicsCommandList_DrawInstanced(l, 3, 1, 0, 0);
        D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                    .Transition = {rt, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                   D3D12_RESOURCE_STATE_COPY_SOURCE}};
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
        D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = fp};
        D3D12_TEXTURE_COPY_LOCATION from = {.pResource = rt, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
        EXPECT(!finish(l));
        ID3D12GraphicsCommandList_Release(l);
        uint8_t *bytes = NULL;
        EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
        const uint32_t wanted = pass == 0 ? 0xff0000ffu : 0xff00ff00u;
        halves[pass][0] = halves[pass][1] = 0;
        for (unsigned y = 0; y < SIDE; y++)
            for (unsigned x = 0; x < SIDE; x++)
                if (((const uint32_t *)(bytes + fp.Offset + y * fp.Footprint.RowPitch))[x] == wanted) halves[pass][x >= SIDE / 2]++;
        ID3D12Resource_Unmap(readback, 0, NULL);
    }
    printf("stencil_ref: written %d red; EQUAL 0xa5 left %d right %d, EQUAL 0x5a left %d right %d\n", halves[0][0] + halves[0][1],
           halves[1][0], halves[1][1], halves[2][0], halves[2][1]);
    EXPECT(halves[0][0] + halves[0][1] == SIDE * SIDE && halves[1][0] == SIDE * SIDE / 2 && halves[1][1] == 0 && halves[2][0] == 0 &&
           halves[2][1] == SIDE * SIDE / 2);

    ID3D12CommandAllocator_Release(a);
    ID3D12Resource_Release(readback);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12DescriptorHeap_Release(dsvs);
    ID3D12Resource_Release(rt);
    ID3D12Resource_Release(ds);
    ID3D12PipelineState_Release(write);
    ID3D12PipelineState_Release(test);
    ID3D12RootSignature_Release(root);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    for (int k = 0; k < 3; k++) free(codes[k]);
    printf("stencil_ref: ok\n");
    return 0;
}
