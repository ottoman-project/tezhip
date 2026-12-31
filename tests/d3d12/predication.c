// Predication and ExecuteIndirect's count buffers, counted on the GPU: an
// occlusion query a case for draws (a quad over an 8 x 4 target, 32 samples each), and tally.cs's
// atomic counter for dispatches (one a thread group).
// - Draws: skipped on zero (EQUAL_ZERO, 0 samples); drawn on zero (NOT_EQUAL_ZERO, 32); a count
//   buffer of 2 of 3 commands (64); predicated on one (NOT_EQUAL_ZERO) with a count buffer (0); and
//   the latch: predicated on a zero that a copy then makes one, still skipped (0).
// - Dispatches: 1 unpredicated; 5 skipped; 2 run; a count buffer of 2 of (1, 2, 4) groups (3); and
//   the same skipped by predication: 6 in all. A second heap counts 4 + 8 groups separately.
// Arguments: constants.vs.dxbc, constants.ps.dxbc, tally.cs.dxbc (tests/d3d12/embedded_cs.py).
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

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 width, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = width, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = flags};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static ID3D12CommandSignature *signature(ID3D12Device *d, D3D12_INDIRECT_ARGUMENT_TYPE type, UINT stride) {
    D3D12_INDIRECT_ARGUMENT_DESC argument = {.Type = type};
    D3D12_COMMAND_SIGNATURE_DESC desc = {.ByteStride = stride, .NumArgumentDescs = 1, .pArgumentDescs = &argument};
    ID3D12CommandSignature *s = NULL;
    if (ID3D12Device_CreateCommandSignature(d, &desc, NULL, &IID_ID3D12CommandSignature, (void **)&s) != S_OK) return NULL;
    return s;
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    size_t vs_size = 0, ps_size = 0, cs_size = 0;
    void *vs = read_file(argv[1], &vs_size), *ps = read_file(argv[2], &ps_size), *cs = read_file(argv[3], &cs_size);
    EXPECT(vs && ps && cs);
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

    // The values the GPU reads: predicates (0 at byte 0, 1 at 8, 0 at 16 that a copy makes 1),
    // dispatch arguments at 64 (1, 2, 4 groups), draw arguments at 128 (three quads), a count of 2
    // at 192.
    ID3D12Resource *upload = buffer(d, D3D12_HEAP_TYPE_UPLOAD, 256, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *values = buffer(d, D3D12_HEAP_TYPE_DEFAULT, 256, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *tally = buffer(d, D3D12_HEAP_TYPE_DEFAULT, 512, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, 256, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(upload && values && tally && readback);
    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(upload, 0, NULL, (void **)&bytes) == S_OK);
    memset(bytes, 0, 256);
    put(bytes + 8, 1);
    put(bytes + 24, 1);
    const uint32_t dispatches[9] = {1, 1, 1, 2, 1, 1, 4, 1, 1}, draws[12] = {4, 1, 0, 0, 4, 1, 0, 0, 4, 1, 0, 0};
    memcpy(bytes + 64, dispatches, sizeof dispatches);
    memcpy(bytes + 128, draws, sizeof draws);
    put(bytes + 192, 2);
    ID3D12Resource_Unmap(upload, 0, NULL);
    ID3D12CommandSignature *dispatch_signature = signature(d, D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH, 12);
    ID3D12CommandSignature *draw_signature = signature(d, D3D12_INDIRECT_ARGUMENT_TYPE_DRAW, 16);
    EXPECT(dispatch_signature && draw_signature);

    uint8_t blob[128];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL, *compute_root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, cs, cs_size, &IID_ID3D12RootSignature, (void **)&compute_root) == S_OK);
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
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    ID3D12PipelineState *pipeline = NULL, *counting = NULL;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {.CS = {cs, cs_size}};
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &cd, &IID_ID3D12PipelineState, (void **)&counting) == S_OK);

    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *rt = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&rt) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *rtvs = NULL, *views = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    ID3D12Device_CreateRenderTargetView(d, rt, NULL, rtv);
    D3D12_DESCRIPTOR_HEAP_DESC vd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 1,
                                     .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &vd, &IID_ID3D12DescriptorHeap, (void **)&views) == S_OK);
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav = {.Format = DXGI_FORMAT_UNKNOWN, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                            .Buffer = {.NumElements = 64, .StructureByteStride = 4}};
    ID3D12Device_CreateUnorderedAccessView(d, tally, NULL, &uav, ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(views));
    ID3D12DescriptorHeap *other = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &vd, &IID_ID3D12DescriptorHeap, (void **)&other) == S_OK);
    uav.Buffer.FirstElement = 64;
    ID3D12Device_CreateUnorderedAccessView(d, tally, NULL, &uav, ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(other));
    D3D12_QUERY_HEAP_DESC qhd = {D3D12_QUERY_HEAP_TYPE_OCCLUSION, 5, 0};
    ID3D12QueryHeap *queries = NULL;
    EXPECT(ID3D12Device_CreateQueryHeap(d, &qhd, &IID_ID3D12QueryHeap, (void **)&queries) == S_OK);

    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, values, 0, upload, 0, 256);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, tally, 0, upload, 0, 256);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, tally, 256, upload, 0, 4);
    D3D12_RESOURCE_BARRIER barriers[2] = {
        {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
         .Transition = {values, 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_PREDICATION}},
        {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION, .Transition = {tally, 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS}}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 2, barriers);

    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv, FALSE, NULL);
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    const uint32_t constants[8] = {0};
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, constants, 0);
    ID3D12GraphicsCommandList_BeginQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 0);
    ID3D12GraphicsCommandList_SetPredication(l, values, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    ID3D12GraphicsCommandList_SetPredication(l, NULL, 0, 0);
    ID3D12GraphicsCommandList_EndQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 0);
    ID3D12GraphicsCommandList_BeginQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 1);
    ID3D12GraphicsCommandList_SetPredication(l, values, 0, D3D12_PREDICATION_OP_NOT_EQUAL_ZERO);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    ID3D12GraphicsCommandList_SetPredication(l, NULL, 0, 0);
    ID3D12GraphicsCommandList_EndQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 1);
    ID3D12GraphicsCommandList_BeginQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 2);
    ID3D12GraphicsCommandList_ExecuteIndirect(l, draw_signature, 3, values, 128, values, 192);
    ID3D12GraphicsCommandList_EndQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 2);
    ID3D12GraphicsCommandList_BeginQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 3);
    ID3D12GraphicsCommandList_SetPredication(l, values, 8, D3D12_PREDICATION_OP_NOT_EQUAL_ZERO);
    ID3D12GraphicsCommandList_ExecuteIndirect(l, draw_signature, 3, values, 128, values, 192);
    ID3D12GraphicsCommandList_SetPredication(l, NULL, 0, 0);
    ID3D12GraphicsCommandList_EndQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 3);
    // The latch: the predicate is 0 when set, 1 by the draw.
    ID3D12GraphicsCommandList_BeginQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 4);
    ID3D12GraphicsCommandList_SetPredication(l, values, 16, D3D12_PREDICATION_OP_EQUAL_ZERO);
    barriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_PREDICATION;
    barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, barriers);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, values, 16, upload, 24, 8);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    ID3D12GraphicsCommandList_SetPredication(l, NULL, 0, 0);
    ID3D12GraphicsCommandList_EndQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 4);
    barriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_PREDICATION;
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, barriers);

    // Dispatches.
    ID3D12GraphicsCommandList_SetPipelineState(l, counting);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, compute_root);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &views);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 0, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(views));
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    // Same pipeline and table index, different heap. Both direct and indirect
    // dispatches must use the second counter until the first heap returns.
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &other);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 0, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(other));
    ID3D12GraphicsCommandList_ExecuteIndirect(l, dispatch_signature, 1, values, 88, NULL, 0);
    ID3D12GraphicsCommandList_Dispatch(l, 8, 1, 1);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &views);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 0, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(views));
    ID3D12GraphicsCommandList_SetPredication(l, values, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
    ID3D12GraphicsCommandList_Dispatch(l, 5, 1, 1);
    ID3D12GraphicsCommandList_SetPredication(l, values, 0, D3D12_PREDICATION_OP_NOT_EQUAL_ZERO);
    ID3D12GraphicsCommandList_Dispatch(l, 2, 1, 1);
    ID3D12GraphicsCommandList_SetPredication(l, NULL, 0, 0);
    ID3D12GraphicsCommandList_ExecuteIndirect(l, dispatch_signature, 3, values, 64, values, 192);
    ID3D12GraphicsCommandList_SetPredication(l, values, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
    ID3D12GraphicsCommandList_ExecuteIndirect(l, dispatch_signature, 3, values, 64, values, 192);
    ID3D12GraphicsCommandList_SetPredication(l, NULL, 0, 0);

    barriers[1].Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barriers[1]);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, tally, 0, 4);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 4, tally, 256, 4);
    ID3D12GraphicsCommandList_ResolveQueryData(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 0, 5, readback, 64);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    uint32_t total = 0, second = 0;
    memcpy(&total, bytes, 4);
    memcpy(&second, bytes + 4, 4);
    UINT64 samples[5];
    memcpy(samples, bytes + 64, sizeof samples);
    printf("tally %u, samples %llu %llu %llu %llu %llu\n", total, (unsigned long long)samples[0], (unsigned long long)samples[1],
           (unsigned long long)samples[2], (unsigned long long)samples[3], (unsigned long long)samples[4]);
    EXPECT(samples[0] == 0 && samples[1] == W * H && samples[2] == 2 * W * H && samples[3] == 0 && samples[4] == 0);
    EXPECT(total == 6);
    EXPECT(second == 12);
    ID3D12Resource_Unmap(readback, 0, NULL);

    ID3D12QueryHeap_Release(queries);
    ID3D12DescriptorHeap_Release(views);
    ID3D12DescriptorHeap_Release(other);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12Resource_Release(rt);
    ID3D12PipelineState_Release(counting);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(compute_root);
    ID3D12RootSignature_Release(root);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandSignature_Release(draw_signature);
    ID3D12CommandSignature_Release(dispatch_signature);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(tally);
    ID3D12Resource_Release(values);
    ID3D12Resource_Release(upload);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    free(vs);
    free(ps);
    free(cs);
    return 0;
}
