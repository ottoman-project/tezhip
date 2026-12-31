// Pipelines made in the background on Metal: many created and drawn with at once, others released
// before they are made, and one that its compiler refuses (a pixel stage reading what its vertex stage does not write), which is created all the
// same and draws nothing, the draws around it unharmed. Arguments: tests/d3d12/targets.vs.dxbc and targets.ps.dxbc, and
// tests/d3d11/stages.ps_color.dxbc for the refused one.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdio.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)
#define COLUMNS 16

static ID3D12Device *d;
static D3D12_GRAPHICS_PIPELINE_STATE_DESC base;

// A pipeline no other here shares: its slope bias is `n`, which nothing drawn feels.
static ID3D12PipelineState *pipeline(D3D12_SHADER_BYTECODE pixel, int n) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = base;
    desc.PS = pixel;
    desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask = 15;
    desc.RasterizerState.SlopeScaledDepthBias = (float)n;
    ID3D12PipelineState *made = NULL;
    const HRESULT hr = ID3D12Device_CreateGraphicsPipelineState(d, &desc, &IID_ID3D12PipelineState, (void **)&made);
    if (hr != S_OK) fprintf(stderr, "pipeline %d: %x\n", n, (unsigned)hr);
    return made;
}

static ID3D12Resource *make(D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC *desc, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    ID3D12Resource *r = NULL;
    ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return r;
}

// Column `c` of the target, its color `c` + 1 in red.
static void column(ID3D12GraphicsCommandList *l, ID3D12PipelineState *p, int c) {
    const float words[8] = {-1 + 2.0f * c / COLUMNS, -1 + 2.0f * (c + 1) / COLUMNS, 0, 0, (c + 1) / 255.0f, 0, 0, 1};
    ID3D12GraphicsCommandList_SetPipelineState(l, p);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, words, 0);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
}

int main(int argc, char **argv) {
    EXPECT(argc == 4);
    static char code[3][65536];
    size_t size[3];
    for (int i = 0; i < 3; i++) {
        FILE *file = fopen(argv[1 + i], "rb");
        EXPECT(file);
        size[i] = fread(code[i], 1, sizeof code[i], file);
        fclose(file);
    }
    ID3D12CommandQueue *q = NULL;
    ID3D12Fence *f = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    D3D12_ROOT_PARAMETER words = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, .Constants = {.Num32BitValues = 8}};
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 1, .pParameters = &words};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                            &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    base = (D3D12_GRAPHICS_PIPELINE_STATE_DESC){.pRootSignature = root, .VS = {code[0], size[0]}, .PS = {code[1], size[1]},
        .SampleMask = ~0u, .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = 1},
        .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, .NumRenderTargets = 1, .SampleDesc = {1, 0}};

    // Released before most are made.
    for (int n = 0; n < 64; n++) {
        ID3D12PipelineState *p = pipeline(base.PS, 100 + n);
        EXPECT(p);
        EXPECT(ID3D12PipelineState_Release(p) == 0);
    }
    ID3D12PipelineState *good[COLUMNS], *refused = NULL;
    for (int c = 0; c < COLUMNS; c++) EXPECT((good[c] = pipeline(base.PS, 1 + c)) != NULL);
    EXPECT((refused = pipeline((D3D12_SHADER_BYTECODE){code[2], size[2]}, 0)) != NULL);

    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = COLUMNS, .Height = 2, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 512, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *image = make(D3D12_HEAP_TYPE_DEFAULT, &td, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource *readback = make(D3D12_HEAP_TYPE_READBACK, &bd, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(image && readback);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *heap = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap) == S_OK);
    const D3D12_CPU_DESCRIPTOR_HANDLE view = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    ID3D12Device_CreateRenderTargetView(d, image, NULL, view);
    const D3D12_VIEWPORT viewport = {0, 0, COLUMNS, 2, 0, 1};
    const D3D12_RECT scissor = {0, 0, COLUMNS, 2};
    const float black[4] = {0, 0, 0, 0};
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, view, black, 0, NULL);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &view, 0, NULL);
    // Columns 0 to 7, then the refused pipeline over them all, then the rest.
    for (int half = 0; half < 2; half++) {
        for (int c = half * COLUMNS / 2; c < (half + 1) * COLUMNS / 2; c++) column(l, good[c], c);
        for (int c = 0; !half && c < COLUMNS; c++) column(l, refused, c);
    }
    D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
        .Transition = {image, 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = image, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
        .PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, COLUMNS, 2, 1, 256}}};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == S_OK);
    unsigned char *mapped = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&mapped) == S_OK);
    int wrong = 0;
    for (int y = 0; y < 2; y++)
        for (int c = 0; c < COLUMNS; c++) {
            const unsigned char *texel = mapped + y * 256 + c * 4;
            if (texel[0] != c + 1 || texel[3] != 255) {
                fprintf(stderr, "column %d row %d: %d %d\n", c, y, texel[0], texel[3]);
                wrong++;
            }
        }
    // Some still being made as the process exits.
    for (int n = 0; n < 32; n++) EXPECT(pipeline(base.PS, 200 + n));
    printf("background: %d wrong texels\n", wrong);
    return wrong != 0;
}
