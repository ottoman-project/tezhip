// Occlusion queries within passes. Every query is a quad scissored to its own rectangle of a 16 x 16
// target, so its count is the rectangle's area, whatever pass counted it: 300 in a row, in an order of their own; one begun
// twice before its result is read, whose second count stands; one drawn to two targets and one around a clear, which add up
// over passes; two heaps' in turn; none drawn, in a pass and before any; binary ones. The list runs again, then another
// with smaller rectangles: counts start over each time. The 300 queries and their draws are one pass
// (TEZHIP_REPLAY_COUNTS reports a line a pass). Arguments: constants.vs.dxbc and constants.ps.dxbc.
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

enum { SIDE = 16, ROW = 300, TWICE = ROW, TARGETS, CLEARED, NONE_IN, NONE_OUT, BINARY, BINARY_NONE, FIRST = 320, SECOND = 340, COUNT = 360 };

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

// The width and height of query `k`'s rectangle, smaller by one in the second list (`less`).
static void sides(int k, int less, int *w, int *h) { *w = 2 + k % 13 - less; *h = 2 + k / 13 % 13 - less; }
static UINT64 area(int k, int less) { int w, h; sides(k, less, &w, &h); return (UINT64)(w * h); }
static void draw(ID3D12GraphicsCommandList *l, int k, int less) {
    int w, h;
    sides(k, less, &w, &h);
    const D3D12_RECT scissor = {1, 1, 1 + w, 1 + h};
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0);
}

static void run(ID3D12GraphicsCommandList *l) {
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, ++fenced) == S_OK && ID3D12Fence_SetEventOnCompletion(f, fenced, NULL) == S_OK);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == S_OK);
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    // The passes replayed, a line each, go to a file.
    setenv("TEZHIP_REPLAY_COUNTS", "1", 1);
    char log[] = "/tmp/tezhip-pass-queries-XXXXXX";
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
    const D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 2 * COUNT * 8, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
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
    const D3D12_QUERY_HEAP_DESC od = {D3D12_QUERY_HEAP_TYPE_OCCLUSION, COUNT, 0};
    ID3D12QueryHeap *heaps[2];
    for (int k = 0; k < 2; k++) EXPECT(ID3D12Device_CreateQueryHeap(d, &od, &IID_ID3D12QueryHeap, (void **)&heaps[k]) == S_OK);

    const D3D12_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    const uint32_t zeros[8] = {0};
    const float black[4] = {0, 0, 0, 0};
    // 0: the queries in a row; 1: every other kind; 2: those again with smaller rectangles.
    ID3D12CommandAllocator *allocators[3];
    ID3D12GraphicsCommandList *lists[3];
    for (int m = 0; m < 3; m++) {
        EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&allocators[m]) == S_OK);
        EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, allocators[m], pipeline, &IID_ID3D12GraphicsCommandList, (void **)&lists[m]) == S_OK);
        ID3D12GraphicsCommandList *l = lists[m];
        const int less = m == 2;
        ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
        ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, zeros, 0);
        ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
        ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &views[0], 0, NULL);
#define BEGIN(h, k) ID3D12GraphicsCommandList_BeginQuery(l, heaps[h], D3D12_QUERY_TYPE_OCCLUSION, k)
#define END(h, k) ID3D12GraphicsCommandList_EndQuery(l, heaps[h], D3D12_QUERY_TYPE_OCCLUSION, k)
#define QUERY(h, k) (BEGIN(h, k), draw(l, k, less), END(h, k))
        if (m != 1)
            for (int n = 0; n < ROW; n++) {
                const int k = n * 77 % ROW;
                QUERY(0, k);
                // A draw no query counts.
                if (n % 10 == 0) draw(l, 168, 0);
            }
        if (m != 0) {
            BEGIN(0, NONE_OUT); END(0, NONE_OUT);
            BEGIN(0, TWICE); draw(l, 168, 0); draw(l, 168, 0); END(0, TWICE);
            QUERY(0, TWICE);
            BEGIN(0, NONE_IN); END(0, NONE_IN);
            BEGIN(0, TARGETS);
            draw(l, TARGETS, less);
            ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &views[1], 0, NULL);
            draw(l, TARGETS, less);
            draw(l, TARGETS, less);
            END(0, TARGETS);
            BEGIN(0, CLEARED);
            draw(l, CLEARED, less);
            ID3D12GraphicsCommandList_ClearRenderTargetView(l, views[1], black, 0, NULL);
            draw(l, CLEARED, less);
            END(0, CLEARED);
            ID3D12GraphicsCommandList_BeginQuery(l, heaps[0], D3D12_QUERY_TYPE_BINARY_OCCLUSION, BINARY);
            draw(l, BINARY, less);
            ID3D12GraphicsCommandList_EndQuery(l, heaps[0], D3D12_QUERY_TYPE_BINARY_OCCLUSION, BINARY);
            ID3D12GraphicsCommandList_BeginQuery(l, heaps[0], D3D12_QUERY_TYPE_BINARY_OCCLUSION, BINARY_NONE);
            ID3D12GraphicsCommandList_EndQuery(l, heaps[0], D3D12_QUERY_TYPE_BINARY_OCCLUSION, BINARY_NONE);
            for (int k = 0; k < 10; k++) { QUERY(1, FIRST + k); QUERY(0, SECOND + k); }
        }
        EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    }
    ID3D12CommandAllocator *a;
    ID3D12GraphicsCommandList *resolve;
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&resolve) == S_OK);
    for (int k = 0; k < 2; k++)
        ID3D12GraphicsCommandList_ResolveQueryData(resolve, heaps[k], D3D12_QUERY_TYPE_OCCLUSION, 0, COUNT, results, k * COUNT * 8);
    EXPECT(ID3D12GraphicsCommandList_Close(resolve) == S_OK);

    // The first two lists, both again, then the smaller.
    int wrong = 0, passes = 0;
    for (int round = 0; round < 3; round++) {
        const int less = round == 2;
        for (int m = less ? 2 : 0; m < (less ? 3 : 2); m++) {
            const int counted = round == 0 && m == 0;
            if (counted) { fflush(stderr); dup2(file, 2); }
            run(lists[m]);
            if (counted) {
                dup2(standard, 2);
                static char text[1 << 20];
                lseek(file, 0, SEEK_SET);
                text[read(file, text, sizeof text - 1)] = 0;
                for (char *at = text; (at = strstr(at, "tezhip_replay backend=")); at++) passes++;
                dup2(open("/dev/null", O_WRONLY), 2);
            }
        }
        UINT64 *values = NULL;
        EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&values) == S_OK);
        memset(values, 0xab, 2 * COUNT * 8);
        ID3D12Resource_Unmap(results, 0, NULL);
        run(resolve);
        dup2(standard, 2);
        EXPECT(ID3D12Resource_Map(results, 0, NULL, (void **)&values) == S_OK);
        for (int k = 0; k < COUNT; k++) {
            UINT64 wanted = k < ROW || k == TWICE || (k >= SECOND && k < SECOND + 10) ? area(k, less) : 0;
            if (k == TARGETS) wanted = 3 * area(k, less);
            if (k == CLEARED) wanted = 2 * area(k, less);
            const int right = k == BINARY ? values[k] != 0 : values[k] == wanted;
            const UINT64 other = k >= FIRST && k < FIRST + 10 ? area(k, less) : 0;
            if (!right || values[COUNT + k] != other) {
                if (wrong++ < 10) fprintf(stderr, "round %d query %d: %llu for %llu, the other heap's %llu for %llu\n", round, k, values[k], wanted,
                                          values[COUNT + k], other);
            }
        }
        ID3D12Resource_Unmap(results, 0, NULL);
        dup2(open("/dev/null", O_WRONLY), 2);
    }
    dup2(standard, 2);
    printf("pass_queries: %d wrong, %d queries in %d passes\n", wrong, ROW, passes);
    EXPECT(wrong == 0 && passes == 1);

    for (int m = 0; m < 3; m++) { ID3D12GraphicsCommandList_Release(lists[m]); ID3D12CommandAllocator_Release(allocators[m]); }
    ID3D12GraphicsCommandList_Release(resolve);
    ID3D12CommandAllocator_Release(a);
    for (int k = 0; k < 2; k++) { ID3D12QueryHeap_Release(heaps[k]); ID3D12Resource_Release(images[k]); }
    ID3D12Resource_Release(results);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    return 0;
}
