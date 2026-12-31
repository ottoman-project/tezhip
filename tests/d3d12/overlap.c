// Occlusion and statistics queries open together. A model counts, for each query, the samples of the
// draws between its BeginQuery and EndQuery, whatever else is open: chains, each begun before the last ends; nests, ended
// innermost and outermost first; queries of two heaps, over a change of target, around clears; 300 within one, in one
// pass; none drawn; binary and precise ones; statistics queries around them and overlapping each other. The list runs
// twice, and one of queries in a row between, which would show counts left in the slots they share. Metal and host
// Vulkan alike. Arguments: constants.vs.dxbc and constants.ps.dxbc.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            exit(1);                                                                                           \
        }                                                                                                      \
    } while (0)

enum { SIDE = 16, COUNT = 1024, STATS = 8 };

static ID3D12Device *d;
static ID3D12CommandQueue *q;
static ID3D12Fence *f;
static UINT64 fenced;

static size_t load(const char *path, void **code) {
    FILE *file = fopen(path, "rb");
    EXPECT(file && (*code = malloc(65536)));
    const size_t size = fread(*code, 1, 65536, file);
    fclose(file);
    return size;
}

static void run(ID3D12GraphicsCommandList *l) {
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, ++fenced) == S_OK && ID3D12Fence_SetEventOnCompletion(f, fenced, NULL) == S_OK);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == S_OK);
}

// The model: each query's samples, whether it is open, and what it should hold. Heap 0 and 1 are occlusion, 2 statistics.
static ID3D12GraphicsCommandList *l;
static ID3D12QueryHeap *heaps[3];
static UINT64 model[3][COUNT], vertices[STATS];
static int opened[3][COUNT], binary[COUNT];
static int turn;
static D3D12_QUERY_TYPE kind(int h, int k) {
    return h == 2 ? D3D12_QUERY_TYPE_PIPELINE_STATISTICS : h == 0 && binary[k] ? D3D12_QUERY_TYPE_BINARY_OCCLUSION : D3D12_QUERY_TYPE_OCCLUSION;
}
static void begin(int h, int k) {
    ID3D12GraphicsCommandList_BeginQuery(l, heaps[h], kind(h, k), k);
    opened[h][k] = 1;
    model[h][k] = 0;
    if (h == 2) vertices[k] = 0;
}
static void end(int h, int k) { ID3D12GraphicsCommandList_EndQuery(l, heaps[h], kind(h, k), k); opened[h][k] = 0; }
static void draw(void) {
    const int w = 1 + turn % 13, t = 1 + turn / 13 % 11;
    turn += 7;
    const D3D12_RECT scissor = {1, 1, 1 + w, 1 + t};
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
    for (int h = 0; h < 3; h++)
        for (int k = 0; k < COUNT; k++) model[h][k] += opened[h][k] ? w * t : 0;
    for (int k = 0; k < STATS; k++) vertices[k] += opened[2][k] ? 4 : 0;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    setenv("TEZHIP_REPLAY_COUNTS", "1", 1);
    char log[] = "/tmp/tezhip-overlap-XXXXXX";
    const int file = mkstemp(log), standard = dup(2);
    EXPECT(file >= 0);
    unlink(log);
    void *code[2];
    size_t size[2];
    for (int k = 0; k < 2; k++) size[k] = load(argv[1 + k], &code[k]);
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    const int metal = !target || !strcmp(target, "metal");
    EXPECT(D3D12CreateDevice(NULL, metal ? D3D_FEATURE_LEVEL_11_0 : TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    const D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    const D3D12_ROOT_PARAMETER words = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, .Constants = {.Num32BitValues = 8}};
    const D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 1, .pParameters = &words};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature,
                                            (void **)&root) == S_OK);
    ID3D10Blob_Release(blob);
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .VS = {code[0], size[0]}, .PS = {code[1], size[1]}, .SampleMask = ~0u,
        .BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL,
        .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = 1},
        .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, .NumRenderTargets = 1, .RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM,
        .SampleDesc = {1, 0}};
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);

    const D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, back = {.Type = D3D12_HEAP_TYPE_READBACK};
    const D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIDE, .Height = SIDE, .DepthOrArraySize = 1, .MipLevels = 1,
        .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}, .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    const D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 4 * COUNT * 8, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
        .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    const D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 2};
    ID3D12DescriptorHeap *rtvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    ID3D12Resource *images[2], *results = NULL;
    D3D12_CPU_DESCRIPTOR_HANDLE views[2];
    for (int k = 0; k < 2; k++) {
        EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL, &IID_ID3D12Resource,
                                                    (void **)&images[k]) == S_OK);
        views[k] = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
        views[k].ptr += k * ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        ID3D12Device_CreateRenderTargetView(d, images[k], NULL, views[k]);
    }
    EXPECT(ID3D12Device_CreateCommittedResource(d, &back, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource,
                                                (void **)&results) == S_OK);
    for (int h = 0; h < 3; h++) {
        const D3D12_QUERY_HEAP_DESC od = {h == 2 ? D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS : D3D12_QUERY_HEAP_TYPE_OCCLUSION, h == 2 ? STATS : COUNT, 0};
        EXPECT(ID3D12Device_CreateQueryHeap(d, &od, &IID_ID3D12QueryHeap, (void **)&heaps[h]) == S_OK);
    }
    const D3D12_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    const uint32_t zeros[8] = {0};
    const float black[4] = {0, 0, 0, 0};
    // 0: 300 queries within one, one pass; 1: the rest; 2: queries in a row, into the first heap's end.
    ID3D12CommandAllocator *allocators[3];
    ID3D12GraphicsCommandList *lists[3];
    for (int m = 0; m < 3; m++) {
        EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&allocators[m]) == S_OK);
        EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, allocators[m], pipeline, &IID_ID3D12GraphicsCommandList, (void **)&lists[m]) == S_OK);
        l = lists[m];
        ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
        ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, zeros, 0);
        ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
        ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &views[0], 0, NULL);
        if (m == 0) {
            begin(0, 0);
            draw();
            for (int k = 1; k <= 300; k++) { begin(k % 3 == 0, k); draw(); end(k % 3 == 0, k); if (k % 10 == 0) draw(); }
            end(0, 0);
        }
        if (m == 1) {
            // A chain: each begins before the last ends.
            begin(0, 400);
            for (int k = 401; k < 440; k++) { draw(); begin(0, k); draw(); end(0, k - 1); }
            draw();
            end(0, 439);
            // Nests, ended innermost first and outermost first, begun before their pass and ended after it.
            for (int way = 0; way < 2; way++) {
                const int from = 440 + 20 * way;
                ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &views[way], 0, NULL);
                for (int k = 0; k < 16; k++) { begin(k & 1, from + k); if (k > 3) draw(); }
                ID3D12GraphicsCommandList_ClearRenderTargetView(l, views[way], black, 0, NULL);
                for (int k = 0; k < 16; k++) {
                    const int which = way ? k : 15 - k;
                    draw();
                    if (k == 8) ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &views[!way], 0, NULL);
                    end(which & 1, from + which);
                }
            }
            // None drawn: in another, over another's end, and with no pass open.
            begin(0, 500); draw(); begin(0, 501); end(0, 501); begin(1, 502); end(0, 500); end(1, 502);
            ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &views[0], 0, NULL);
            begin(0, 503); begin(0, 504); end(0, 504); draw(); end(0, 503);
            // Binary ones over precise ones, and alone together.
            for (int k = 510; k < 515; k++) binary[k] = 1;
            begin(0, 510); draw(); begin(0, 520); draw(); end(0, 510); draw(); begin(0, 511); end(0, 520); draw(); begin(0, 512); end(0, 511);
            begin(0, 513); end(0, 512); draw(); end(0, 513);
            // Statistics around an occlusion query and over one another.
            begin(2, 0); draw(); begin(0, 530); draw(); begin(2, 1); draw(); end(2, 0); draw(); end(0, 530); draw(); end(2, 1);
            begin(2, 2); begin(2, 3); draw(); end(2, 3); draw(); end(2, 2);
            // An index begun again while its heap's others are open.
            begin(0, 540); begin(0, 541); draw(); end(0, 541); begin(0, 541); draw(); draw(); end(0, 541); draw(); end(0, 540);
        }
        if (m == 2) for (int k = 600; k < 1000; k++) { begin(0, k); draw(); end(0, k); }
        EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    }
    // A query begun while open is a mistake.
    ID3D12CommandAllocator *a;
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    for (int k = 0; k < 2; k++) ID3D12GraphicsCommandList_BeginQuery(l, heaps[1], D3D12_QUERY_TYPE_OCCLUSION, 5);
    EXPECT(FAILED(ID3D12GraphicsCommandList_Close(l)));
    ID3D12GraphicsCommandList_Release(l);
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    ID3D12GraphicsCommandList_ResolveQueryData(l, heaps[0], D3D12_QUERY_TYPE_OCCLUSION, 0, COUNT, results, 0);
    ID3D12GraphicsCommandList_ResolveQueryData(l, heaps[1], D3D12_QUERY_TYPE_OCCLUSION, 0, COUNT, results, COUNT * 8);
    ID3D12GraphicsCommandList_ResolveQueryData(l, heaps[2], D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0, 4, results, 2 * COUNT * 8);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);

    const int open_null = open("/dev/null", O_WRONLY);
    int wrong = 0, passes = 0;
    for (int round = 0; round < 2; round++) {
        for (int m = 0; m < 3; m++) {
            fflush(stderr);
            dup2(round == 0 && m == 0 ? file : open_null, 2);
            run(lists[m]);
            dup2(standard, 2);
        }
        UINT64 *values = NULL;
        EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&values) == S_OK);
        memset(values, 0xab, 4 * COUNT * 8);
        ID3D12Resource_Unmap(results, 0, NULL);
        dup2(open_null, 2);
        run(l);
        dup2(standard, 2);
        EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&values) == S_OK);
        for (int h = 0; h < 2; h++)
            for (int k = 0; k < COUNT; k++) {
                const UINT64 got = values[h * COUNT + k];
                if (h == 0 && binary[k] ? (got != 0) != (model[h][k] != 0) : got != model[h][k])
                    if (wrong++ < 10) fprintf(stderr, "round %d heap %d query %d: %llu for %llu\n", round, h, k, got, model[h][k]);
            }
        for (int k = 0; k < 4; k++) {
            const D3D12_QUERY_DATA_PIPELINE_STATISTICS *s = (const D3D12_QUERY_DATA_PIPELINE_STATISTICS *)(values + 2 * COUNT) + k;
            if (s->PSInvocations != model[2][k] || s->IAVertices != vertices[k] || s->VSInvocations != vertices[k])
                if (wrong++ < 20) fprintf(stderr, "round %d statistics %d: %llu samples for %llu, %llu vertices for %llu\n", round, k, s->PSInvocations,
                                          model[2][k], s->IAVertices, vertices[k]);
        }
        ID3D12Resource_Unmap(results, 0, NULL);
    }
    static char text[1 << 16];
    lseek(file, 0, SEEK_SET);
    text[read(file, text, sizeof text - 1)] = 0;
    for (char *at = text; (at = strstr(at, "tezhip_replay backend=")); at++) passes++;
    printf("overlap: %d wrong, 301 queries in %d passes\n", wrong, passes);
    EXPECT(wrong == 0 && passes == 1);

    for (int m = 0; m < 3; m++) { ID3D12GraphicsCommandList_Release(lists[m]); ID3D12CommandAllocator_Release(allocators[m]); }
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    for (int k = 0; k < 3; k++) ID3D12QueryHeap_Release(heaps[k]);
    for (int k = 0; k < 2; k++) ID3D12Resource_Release(images[k]);
    ID3D12Resource_Release(results);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    return 0;
}
