// ExecuteIndirect with root arguments (Metal): commands that set root
// constants, or a root CBV's address, then draw a quad with additive blending, each its color: red,
// green and blue over black.
// - Target 0: root constants, 3 commands: white.
// - Target 1: root constants, a count buffer of 2 (yellow), then in the same pass a draw with the
//   list's own constants (0, 0.5, 0): (1, 1.5, 0).
// - Target 2: a root CBV a command, 3 commands: white.
// - Target 3: a draw in a pass of its own, with the list's own root constants: (0, 0.5, 0).
// - Target 4: root constants with the count buffer, skipped by a predicate: black.
// - Host Vulkan also dispatches: two commands each setting rootviews.cs's root UAV, then the list's own.
// MoltenVK has none: E_NOTIMPL at Close, as Metal's dispatches.
// Arguments: constants.vs.dxbc and constants.ps.dxbc (a quad strip, its color from b0), rootviews.cs.dxbc.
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

enum { W = 4, H = 4, PITCH = 256, TARGETS = 5, WORDS = 16 };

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

// One RTS0 part of one parameter at b0 for the pixel stage: 8 root constants, or a root CBV.
static size_t root_signature(uint8_t *out, int cbv) {
    uint8_t part[48] = {0};
    uint32_t size = cbv ? 44 : 48;
    put(part + 0, 1);
    put(part + 4, 1);
    put(part + 8, 24);
    put(part + 16, size);
    put(part + 24, cbv ? D3D12_ROOT_PARAMETER_TYPE_CBV : D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS);
    put(part + 28, D3D12_SHADER_VISIBILITY_PIXEL);
    put(part + 32, 36);
    if (!cbv) put(part + 44, 8);
    size_t total = 32 + 4 + 8 + size;
    memset(out, 0, 44);
    memcpy(out, "DXBC", 4);
    put(out + 20, 1);
    put(out + 24, (uint32_t)total);
    put(out + 28, 1);
    put(out + 32, 36);
    memcpy(out + 36, "RTS0", 4);
    put(out + 40, size);
    memcpy(out + 44, part, size);
    return total;
}

// A root CBV (b0), SRV (t0) and UAV (u0), rootviews.cs's.
static size_t view_signature(uint8_t *out) {
    size_t total = root_signature(out, 1);
    uint8_t *part = out + 44;
    const uint32_t kinds[3] = {D3D12_ROOT_PARAMETER_TYPE_CBV, D3D12_ROOT_PARAMETER_TYPE_SRV, D3D12_ROOT_PARAMETER_TYPE_UAV};
    memset(part, 0, 84);
    put(part, 1);
    put(part + 4, 3);
    put(part + 8, 24);
    put(part + 16, 84);
    for (int k = 0; k < 3; ++k) {
        put(part + 24 + 12 * k, kinds[k]);
        put(part + 32 + 12 * k, 60 + 8 * k);
    }
    put(out + 40, 84);
    put(out + 24, (uint32_t)(total += 84 - 44));
    return total;
}

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 width, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = width, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

// A color's five constant words: r, g, b, 0, then 1.0's bits (the alpha word).
static void color_words(uint8_t *at, float r, float g, float b) {
    float rgb[4] = {r, g, b, 0}, one = 1;
    memcpy(at, rgb, 16);
    memcpy(at + 16, &one, 4);
}

static ID3D12PipelineState *pipeline_of(ID3D12Device *d, ID3D12RootSignature *root, void *vs, size_t vs_size, void *ps, size_t ps_size) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root,
                                             .VS = {vs, vs_size},
                                             .PS = {ps, ps_size},
                                             .SampleMask = UINT32_MAX,
                                             .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE,
                                                                 .DepthClipEnable = TRUE},
                                             .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
                                             .NumRenderTargets = 1,
                                             .RTVFormats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                             .SampleDesc = {1, 0}};
    D3D12_RENDER_TARGET_BLEND_DESC *b = &pd.BlendState.RenderTarget[0];
    b->BlendEnable = TRUE;
    b->SrcBlend = b->DestBlend = b->SrcBlendAlpha = b->DestBlendAlpha = D3D12_BLEND_ONE;
    b->BlendOp = b->BlendOpAlpha = D3D12_BLEND_OP_ADD;
    b->RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    ID3D12PipelineState *p = NULL;
    if (ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&p) != S_OK) return NULL;
    return p;
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    size_t vs_size = 0, ps_size = 0;
    void *vs = read_file(argv[1], &vs_size), *ps = read_file(argv[2], &ps_size);
    size_t cs_size = 0;
    void *cs = read_file(argv[3], &cs_size);
    EXPECT(vs && ps && cs);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    int metal = !target || !strcmp(target, "metal");
    int runs = 1, dispatches = !metal;
#ifdef __APPLE__
    runs = metal;
    dispatches = 0;
#endif
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    uint8_t blob[160];
    ID3D12RootSignature *constant_root = NULL, *cbv_root = NULL;
    size_t blob_size = root_signature(blob, 0);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&constant_root) == S_OK);
    blob_size = root_signature(blob, 1);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&cbv_root) == S_OK);
    ID3D12PipelineState *constant_pipeline = pipeline_of(d, constant_root, vs, vs_size, ps, ps_size);
    ID3D12PipelineState *cbv_pipeline = pipeline_of(d, cbv_root, vs, vs_size, ps, ps_size);
    EXPECT(constant_pipeline && cbv_pipeline);

    // Signatures: 5 constants then a draw (36 bytes); a root CBV then a draw (24 bytes).
    D3D12_INDIRECT_ARGUMENT_DESC constant_args[2] = {{.Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT, .Constant = {0, 0, 5}},
                                                     {.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW}};
    D3D12_INDIRECT_ARGUMENT_DESC cbv_args[2] = {{.Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW, .ConstantBufferView = {0}},
                                                {.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW}};
    D3D12_COMMAND_SIGNATURE_DESC sd = {.ByteStride = 36, .NumArgumentDescs = 2, .pArgumentDescs = constant_args};
    ID3D12CommandSignature *constant_signature = NULL, *cbv_signature = NULL, *refused = NULL;
    EXPECT(ID3D12Device_CreateCommandSignature(d, &sd, constant_root, &IID_ID3D12CommandSignature, (void **)&constant_signature) == S_OK);
    // Constants past the parameter's 8 values are refused.
    constant_args[0].Constant.DestOffsetIn32BitValues = 4;
    EXPECT(ID3D12Device_CreateCommandSignature(d, &sd, constant_root, &IID_ID3D12CommandSignature, (void **)&refused) == E_INVALIDARG);
    sd.ByteStride = 24;
    sd.pArgumentDescs = cbv_args;
    EXPECT(ID3D12Device_CreateCommandSignature(d, &sd, cbv_root, &IID_ID3D12CommandSignature, (void **)&cbv_signature) == S_OK);

    // Arguments: constant commands at 0 (36 bytes apart), CBV commands at 128 (24 apart), a count
    // of 2 at 256, a zero predicate at 264, colors for the CBVs at 512, 768 and 1024; for the dispatches, input at 1280,
    // parameters at 1536 and commands at 1792 (20 apart).
    ID3D12Resource *args = buffer(d, D3D12_HEAP_TYPE_UPLOAD, 2048, D3D12_RESOURCE_STATE_GENERIC_READ);
    EXPECT(args);
    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(args, 0, NULL, (void **)&bytes) == S_OK);
    memset(bytes, 0, 2048);
    const float colors[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const uint32_t draw[4] = {4, 1, 0, 0};
    D3D12_GPU_VIRTUAL_ADDRESS base = ID3D12Resource_GetGPUVirtualAddress(args);
    for (int k = 0; k < 3; ++k) {
        color_words(bytes + 36 * k, colors[k][0], colors[k][1], colors[k][2]);
        memcpy(bytes + 36 * k + 20, draw, 16);
        D3D12_GPU_VIRTUAL_ADDRESS cbv = base + 512 + 256 * k;
        memcpy(bytes + 128 + 24 * k, &cbv, 8);
        memcpy(bytes + 128 + 24 * k + 8, draw, 16);
        color_words(bytes + 512 + 256 * k, colors[k][0], colors[k][1], colors[k][2]);
    }
    put(bytes + 256, 2);
    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC od = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 3 * WORDS * 4, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
    ID3D12Resource *output = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &od, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, NULL,
                                                &IID_ID3D12Resource, (void **)&output) == S_OK);
    D3D12_GPU_VIRTUAL_ADDRESS written = ID3D12Resource_GetGPUVirtualAddress(output);
    for (int k = 0; k < WORDS; ++k) put(bytes + 1280 + 4 * k, 7 * k);
    put(bytes + 1536, 3);
    put(bytes + 1540, 5);
    for (int k = 0; k < 2; ++k) {
        D3D12_GPU_VIRTUAL_ADDRESS to = written + 4 * WORDS * k;
        memcpy(bytes + 1792 + 20 * k, &to, 8);
        for (int g = 0; g < 3; ++g) put(bytes + 1800 + 20 * k + 4 * g, 1);
    }
    ID3D12Resource_Unmap(args, 0, NULL);

    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *targets[TARGETS];
    for (int i = 0; i < TARGETS; ++i)
        EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                    &IID_ID3D12Resource, (void **)&targets[i]) == S_OK);
    ID3D12Resource *results = buffer(d, D3D12_HEAP_TYPE_READBACK, TARGETS * PITCH * H + 3 * WORDS * 4, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = TARGETS};
    ID3D12DescriptorHeap *rtvs = NULL;
    EXPECT(results && ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[TARGETS];
    UINT increment = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (int i = 0; i < TARGETS; ++i) {
        rtv[i].ptr = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs).ptr + i * increment;
        ID3D12Device_CreateRenderTargetView(d, targets[i], NULL, rtv[i]);
    }

    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, constant_pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    if (!runs) {
        ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, constant_root);
        ID3D12GraphicsCommandList_ExecuteIndirect(l, constant_signature, 3, args, 0, NULL, 0);
        EXPECT(ID3D12GraphicsCommandList_Close(l) == E_NOTIMPL);
        printf("d3d12 rooted: E_NOTIMPL over MoltenVK\n");
        return 0;
    }
    const float black[4] = {0, 0, 0, 0};
    for (int i = 0; i < TARGETS; ++i) ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv[i], black, 0, NULL);
    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, constant_root);
    // The list's own constants, which the commands' replace and the last draw reads.
    uint8_t own[32] = {0};
    color_words(own, 0, 0.5f, 0);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, own, 0);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv[0], FALSE, NULL);
    ID3D12GraphicsCommandList_ExecuteIndirect(l, constant_signature, 3, args, 0, NULL, 0);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv[1], FALSE, NULL);
    ID3D12GraphicsCommandList_ExecuteIndirect(l, constant_signature, 3, args, 0, args, 256);
    // In the same pass: the list's own words again.
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv[3], FALSE, NULL);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv[4], FALSE, NULL);
    ID3D12GraphicsCommandList_SetPredication(l, args, 264, D3D12_PREDICATION_OP_EQUAL_ZERO);
    ID3D12GraphicsCommandList_ExecuteIndirect(l, constant_signature, 3, args, 0, args, 256);
    ID3D12GraphicsCommandList_SetPredication(l, NULL, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
    ID3D12GraphicsCommandList_SetPipelineState(l, cbv_pipeline);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, cbv_root);
    // The root CBV is left for the commands to set.
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv[2], FALSE, NULL);
    ID3D12GraphicsCommandList_ExecuteIndirect(l, cbv_signature, 3, args, 128, NULL, 0);
    for (int i = 0; i < TARGETS; ++i) {
        D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                          .Transition = {targets[i], 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE}};
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION to = {.pResource = results, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                          .PlacedFootprint = {(UINT64)i * PITCH * H, {DXGI_FORMAT_R32G32B32A32_FLOAT, W, H, 1, PITCH}}};
        D3D12_TEXTURE_COPY_LOCATION from = {.pResource = targets[i], .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    }
    if (dispatches) {
        blob_size = view_signature(blob);
        ID3D12RootSignature *view_root = NULL;
        EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&view_root) == S_OK);
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {.pRootSignature = view_root, .CS = {cs, cs_size}};
        ID3D12PipelineState *kernel = NULL;
        EXPECT(ID3D12Device_CreateComputePipelineState(d, &cd, &IID_ID3D12PipelineState, (void **)&kernel) == S_OK);
        D3D12_INDIRECT_ARGUMENT_DESC uav_args[2] = {{.Type = D3D12_INDIRECT_ARGUMENT_TYPE_UNORDERED_ACCESS_VIEW, .UnorderedAccessView = {2}},
                                                    {.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH}};
        sd.ByteStride = 20;
        sd.pArgumentDescs = uav_args;
        ID3D12CommandSignature *uav_signature = NULL;
        EXPECT(ID3D12Device_CreateCommandSignature(d, &sd, view_root, &IID_ID3D12CommandSignature, (void **)&uav_signature) == S_OK);
        ID3D12GraphicsCommandList_SetPipelineState(l, kernel);
        ID3D12GraphicsCommandList_SetComputeRootSignature(l, view_root);
        ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(l, 0, base + 1536);
        ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(l, 1, base + 1280);
        ID3D12GraphicsCommandList_ExecuteIndirect(l, uav_signature, 2, args, 1792, NULL, 0);
        // The list's own UAV, set before commands that change it, read after them.
        ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 2, written + 8 * WORDS);
        ID3D12GraphicsCommandList_ExecuteIndirect(l, uav_signature, 2, args, 1792, NULL, 0);
        ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
        D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                          .Transition = {output, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}};
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
        ID3D12GraphicsCommandList_CopyBufferRegion(l, results, TARGETS * PITCH * H, output, 0, 3 * WORDS * 4);
        ID3D12CommandSignature_Release(uav_signature);
        ID3D12RootSignature_Release(view_root);
        ID3D12PipelineState_Release(kernel);
    }
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&bytes) == S_OK);
    const float expected[TARGETS][3] = {{1, 1, 1}, {1, 1.5f, 0}, {1, 1, 1}, {0, 0.5f, 0}, {0, 0, 0}};
    for (int i = 0; i < TARGETS; ++i)
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const float *t = (const float *)(bytes + i * PITCH * H + y * PITCH + x * 16);
                if (t[0] != expected[i][0] || t[1] != expected[i][1] || t[2] != expected[i][2]) {
                    fprintf(stderr, "target %d texel (%d, %d): %g %g %g\n", i, x, y, t[0], t[1], t[2]);
                    return 1;
                }
            }
    for (uint32_t k = 0; dispatches && k < 3 * WORDS; ++k) {
        uint32_t word = 0;
        memcpy(&word, bytes + TARGETS * PITCH * H + 4 * k, 4);
        if (word != 7 * (k % WORDS) * 3 + 5) {
            fprintf(stderr, "dispatched word %u: %u\n", k, word);
            return 1;
        }
    }
    ID3D12Resource_Unmap(results, 0, NULL);
    ID3D12Resource_Release(output);

    ID3D12GraphicsCommandList_Release(l);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12Resource_Release(results);
    for (int i = 0; i < TARGETS; ++i) ID3D12Resource_Release(targets[i]);
    ID3D12Resource_Release(args);
    ID3D12CommandSignature_Release(cbv_signature);
    ID3D12CommandSignature_Release(constant_signature);
    ID3D12PipelineState_Release(cbv_pipeline);
    ID3D12PipelineState_Release(constant_pipeline);
    ID3D12RootSignature_Release(cbv_root);
    ID3D12RootSignature_Release(constant_root);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(vs);
    free(ps);
    printf("d3d12 rooted: ok\n");
    return 0;
}
