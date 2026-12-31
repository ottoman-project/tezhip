// Several render targets and depth-stencil targets: rectangles drawn into an
// RGBA8 and an R32_FLOAT render target bound together (a contiguous RTV range), first with a
// D32_FLOAT depth test (LESS, written) after ClearDepthStencilView, then with a D24_UNORM_S8_UINT
// target whose stencil one draw writes (REPLACE, OMSetStencilRef) and the next tests (EQUAL);
// then a rectangle of the color target is cleared, half of it outside the target. Both targets
// are read back and checked.
// Arguments: the vertex and pixel stages' DXBC (targets.vs.dxbc, targets.ps.dxbc).
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <math.h>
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

enum { W = 8, H = 4 };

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

// A DXBC container holding one RTS0 part: 8 root constants at b0, visible to every stage.
static size_t root_signature(uint8_t *out) {
    uint8_t part[24 + 12 + 12];
    put(part + 0, 1);
    put(part + 4, 1);
    put(part + 8, 24);
    put(part + 12, 0);
    put(part + 16, 48);
    put(part + 20, 0);
    put(part + 24, D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS);
    put(part + 28, D3D12_SHADER_VISIBILITY_ALL);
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

static void rectangle(ID3D12GraphicsCommandList *l, float x0, float x1, float z, float r, float g, float b) {
    const float values[8] = {x0, x1, z, 0, r, g, b, 1};
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, values, 0);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
}

static ID3D12Resource *texture(ID3D12Device *d, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1,
                                .MipLevels = 1, .Format = format, .SampleDesc = {1, 0}, .Flags = flags};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static void transition(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    size_t vs_size = 0, ps_size = 0;
    void *vs = read_file(argv[1], &vs_size), *ps = read_file(argv[2], &ps_size);
    EXPECT(vs && ps);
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

    uint8_t blob[128];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);

    // The depth pipeline: LESS, written, into D32_FLOAT.
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root,
                                             .VS = {vs, vs_size},
                                             .PS = {ps, ps_size},
                                             .SampleMask = UINT32_MAX,
                                             .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE,
                                                                 .DepthClipEnable = TRUE},
                                             .DepthStencilState = {.DepthEnable = TRUE, .DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL,
                                                                   .DepthFunc = D3D12_COMPARISON_FUNC_LESS},
                                             .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
                                             .NumRenderTargets = 2,
                                             .RTVFormats = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32_FLOAT},
                                             .DSVFormat = DXGI_FORMAT_D32_FLOAT,
                                             .SampleDesc = {1, 0}};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.BlendState.RenderTarget[1].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    ID3D12PipelineState *depth_pipeline = NULL, *mark_pipeline = NULL, *test_pipeline = NULL;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&depth_pipeline) == S_OK);
    // The stencil pipelines, into D24_UNORM_S8_UINT without depth tests: one replacing the stencil
    // with the reference, one drawing where it equals the reference.
    pd.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
    pd.DepthStencilState = (D3D12_DEPTH_STENCIL_DESC){
        .StencilEnable = TRUE, .StencilReadMask = 0xff, .StencilWriteMask = 0xff,
        .FrontFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_REPLACE, D3D12_COMPARISON_FUNC_ALWAYS},
        .BackFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_REPLACE, D3D12_COMPARISON_FUNC_ALWAYS}};
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&mark_pipeline) == S_OK);
    pd.DepthStencilState.FrontFace = (D3D12_DEPTH_STENCILOP_DESC){D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
                                                                  D3D12_COMPARISON_FUNC_EQUAL};
    pd.DepthStencilState.BackFace = pd.DepthStencilState.FrontFace;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&test_pipeline) == S_OK);
    // A depth-stencil format that is no depth format is taken (Direct3D 12 takes it, as vkd3d's
    // tests show), as no depth-stencil target.
    pd.DSVFormat = DXGI_FORMAT_R32_FLOAT;
    ID3D12PipelineState *taken = NULL;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&taken) == S_OK && taken);
    if (taken)
        ID3D12PipelineState_Release(taken);

    ID3D12Resource *color = texture(d, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource *depth = texture(d, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource *d32 = texture(d, DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    ID3D12Resource *d24 = texture(d, DXGI_FORMAT_R24G8_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    EXPECT(color && depth && d32 && d24);

    // Two RTVs side by side, for a contiguous range; two DSVs.
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 2};
    ID3D12DescriptorHeap *rtvs = NULL, *dsvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&dsvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv1 = {rtv.ptr + ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV)};
    ID3D12Device_CreateRenderTargetView(d, color, NULL, rtv);
    ID3D12Device_CreateRenderTargetView(d, depth, NULL, rtv1);
    D3D12_CPU_DESCRIPTOR_HANDLE dsv32 = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(dsvs);
    D3D12_CPU_DESCRIPTOR_HANDLE dsv24 = {dsv32.ptr + ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_DSV)};
    ID3D12Device_CreateDepthStencilView(d, d32, NULL, dsv32);
    D3D12_DEPTH_STENCIL_VIEW_DESC dd = {.Format = DXGI_FORMAT_D24_UNORM_S8_UINT, .ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D};
    ID3D12Device_CreateDepthStencilView(d, d24, &dd, dsv24);

    // Readback: the color target's footprint, then the float target's.
    D3D12_RESOURCE_DESC cd = ID3D12Resource_GetDesc(color);
    D3D12_RESOURCE_DESC fd = ID3D12Resource_GetDesc(depth);
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT color_fp, float_fp;
    UINT64 color_bytes = 0, float_bytes = 0;
    ID3D12Device_GetCopyableFootprints(d, &cd, 0, 1, 0, &color_fp, NULL, NULL, &color_bytes);
    ID3D12Device_GetCopyableFootprints(d, &fd, 0, 1, 0, &float_fp, NULL, NULL, &float_bytes);
    float_fp.Offset = (color_bytes + 511) & ~(UINT64)511;
    D3D12_HEAP_PROPERTIES readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = float_fp.Offset + float_bytes, .Height = 1,
                              .DepthOrArraySize = 1, .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *readback = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&readback) == S_OK);

    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, depth_pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    const float black[4] = {0, 0, 0, 0}, minus_one[4] = {-1, -1, -1, -1};
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, black, 0, NULL);
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv1, minus_one, 0, NULL);
    ID3D12GraphicsCommandList_ClearDepthStencilView(l, dsv32, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, NULL);
    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 2, &rtv, TRUE, &dsv32);
    // Red everywhere at 0.5; green on the left at 0.75, behind it; blue on the right at 0.25, in
    // front of it.
    rectangle(l, -1, 1, 0.5f, 1, 0, 0);
    rectangle(l, -1, 0, 0.75f, 0, 1, 0);
    rectangle(l, 0, 1, 0.25f, 0, 0, 1);
    // The stencil: cleared to 0 with depth, 1 written over the left quarter (white), then yellow
    // where it is 1.
    ID3D12GraphicsCommandList_ClearDepthStencilView(l, dsv24, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, NULL);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 2, &rtv, TRUE, &dsv24);
    ID3D12GraphicsCommandList_SetPipelineState(l, mark_pipeline);
    ID3D12GraphicsCommandList_OMSetStencilRef(l, 1);
    rectangle(l, -1, -0.5f, 0.125f, 1, 1, 1);
    ID3D12GraphicsCommandList_SetPipelineState(l, test_pipeline);
    rectangle(l, -1, 1, 0.0625f, 1, 1, 0);
    // Columns 6 and 7 of rows 1 to 3 white (the rectangle reaches past the target's right and
    // bottom edges).
    const float white[4] = {1, 1, 1, 1};
    const D3D12_RECT rect = {6, 1, 12, 9};
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, white, 1, &rect);
    transition(l, color, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transition(l, depth, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = color_fp};
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = color, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    to.PlacedFootprint = float_fp;
    from.pResource = depth;
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    // Columns 0-1 yellow at 0.0625; 2-3 red at 0.5; 4-7 blue at 0.25, but white in columns 6-7 of
    // rows 1-3.
    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    int failed = 0;
    for (unsigned y = 0; y < H; ++y)
        for (unsigned x = 0; x < W; ++x) {
            const uint8_t *texel = bytes + color_fp.Offset + y * color_fp.Footprint.RowPitch + 4 * x;
            float value;
            memcpy(&value, bytes + float_fp.Offset + y * float_fp.Footprint.RowPitch + 4 * x, 4);
            const uint8_t *expected = x < 2 ? (const uint8_t[]){255, 255, 0, 255} : x < 4 ? (const uint8_t[]){255, 0, 0, 255}
                                    : x >= 6 && y >= 1                       ? (const uint8_t[]){255, 255, 255, 255}
                                                                             : (const uint8_t[]){0, 0, 255, 255};
            float expected_value = x < 2 ? 0.0625f : x < 4 ? 0.5f : 0.25f;
            if (memcmp(texel, expected, 4) || fabsf(value - expected_value) > 1e-6f) {
                fprintf(stderr, "(%u,%u): %u %u %u %u, %g\n", x, y, texel[0], texel[1], texel[2], texel[3], value);
                failed = 1;
            }
        }
    ID3D12Resource_Unmap(readback, 0, NULL);
    EXPECT(!failed);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(d24);
    ID3D12Resource_Release(d32);
    ID3D12Resource_Release(depth);
    ID3D12Resource_Release(color);
    ID3D12DescriptorHeap_Release(dsvs);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12PipelineState_Release(test_pipeline);
    ID3D12PipelineState_Release(mark_pipeline);
    ID3D12PipelineState_Release(depth_pipeline);
    ID3D12RootSignature_Release(root);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(vs);
    free(ps);
    printf("drew into two render targets with depth and stencil tests\n");
    return 0;
}
