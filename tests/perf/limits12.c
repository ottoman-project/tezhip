// tests/perf/limits.c for D3D12: frames of two in flight, one command list each unless the case says otherwise. Arguments: the
// shaders' directory, a case and its size.
//   targets N    N render targets, each drawn to with one depth buffer
//   addresses N  N draws, each with a constant buffer in a resource of its own
//   tables N     N draws, each with a descriptor table of its own
//   states N     N pipelines, a draw each
//   barriers N   N textures, each transitioned to a shader resource and back
//   buffers N    N copies of 256 bytes between two buffers
//   indirect N   N ExecuteIndirect calls of a draw
//   queries N    N occlusion queries, resolved
//   overlap N    N of them, each begun before the last ends
//   lists N      N command lists of 4 draws in one execution
//   executes N   N executions of a list of 4 draws, a fence signaled after each
//   descriptors N  N shader resource views copied between heaps
//   made N       20 committed buffers made and released, with N others alive
#define CINTERFACE
#define COBJMACROS
#define INITGUID
#include <tezhip/d3d12.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define OK(x) do { HRESULT r_ = (x); if (r_ < 0) { fprintf(stderr, "line %d: %x\n", __LINE__, (unsigned)r_); exit(1); } } while (0)
#define FRAMES 90
#define WARM 30
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
static int order(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static char codes[2][65536];
static size_t load(const char *directory, const char *name, char *to) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    size_t n = fread(to, 1, 65536, f);
    fclose(f);
    return n;
}
static ID3D12Device *d;
static ID3D12Resource *buffer(UINT64 bytes, D3D12_HEAP_TYPE type) {
    const D3D12_HEAP_PROPERTIES heap = {.Type = type};
    const D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = bytes, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
                                      .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *made;
    OK(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ :
        D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&made));
    return made;
}
static ID3D12Resource *texture(DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    const D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    const D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 16, .Height = 16, .DepthOrArraySize = 1, .MipLevels = 1,
                                      .Format = format, .SampleDesc = {1, 0}, .Flags = flags};
    ID3D12Resource *made;
    OK(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&made));
    return made;
}
static ID3D12DescriptorHeap *heap_of(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, int visible) {
    const D3D12_DESCRIPTOR_HEAP_DESC desc = {.Type = type, .NumDescriptors = count,
                                             .Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE};
    ID3D12DescriptorHeap *made;
    OK(ID3D12Device_CreateDescriptorHeap(d, &desc, &IID_ID3D12DescriptorHeap, (void **)&made));
    return made;
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    const char *what = argv[2];
    const int n = atoi(argv[3]);
#define IS(name) (!strcmp(what, name))
    const size_t vs = load(argv[1], "vs", codes[0]), ps = load(argv[1], "ps", codes[1]);
    OK(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&d));
    const D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q;
    ID3D12Fence *fence;
    OK(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q));
    OK(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));
    const D3D12_DESCRIPTOR_RANGE range = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    const D3D12_ROOT_PARAMETER parameters[2] = {{.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV}, {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
                                                 .DescriptorTable = {1, &range}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL}};
    const D3D12_STATIC_SAMPLER_DESC sampler = {.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT, .AddressU = 3, .AddressV = 3, .AddressW = 3, .MaxLOD = 1000,
                                               .ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL};
    const D3D12_ROOT_SIGNATURE_DESC rd = {2, parameters, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ID3DBlob *blob;
    ID3D12RootSignature *root;
    OK(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL));
    OK(ID3D12Device_CreateRootSignature(d, 0, blob->lpVtbl->GetBufferPointer(blob), blob->lpVtbl->GetBufferSize(blob), &IID_ID3D12RootSignature, (void **)&root));
    const D3D12_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    ID3D12PipelineState **states = calloc(n + 1, sizeof *states);
    for (int k = 0; k < (IS("states") ? n : 1); k++) {
        const D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .VS = {codes[0], vs}, .PS = {codes[1], ps},
            .BlendState.RenderTarget[0].RenderTargetWriteMask = 15, .SampleMask = ~0u,
            .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthBias = k, .DepthClipEnable = 1},
            .DepthStencilState = {.DepthEnable = 1, .DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL, .DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS},
            .InputLayout = {&element, 1}, .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, .NumRenderTargets = 1,
            .RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM, .DSVFormat = DXGI_FORMAT_D32_FLOAT, .SampleDesc = {1, 0}};
        OK(ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&states[k]));
    }
    const int targets = IS("targets") ? n : 1, tables = IS("tables") || IS("descriptors") ? n : 1, addresses = IS("addresses") ? n : 1;
    ID3D12DescriptorHeap *rtvs = heap_of(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, targets, 0), *dsvs = heap_of(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, 0);
    ID3D12DescriptorHeap *views = heap_of(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, tables * 2, 1), *staged = heap_of(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, tables, 0);
    const UINT rtv_step = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const UINT view_step = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv0 = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs), dsv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(dsvs);
    const D3D12_CPU_DESCRIPTOR_HANDLE views0 = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(views), staged0 = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(staged);
    const D3D12_GPU_DESCRIPTOR_HANDLE tables0 = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(views);
#define RTV(k) ((D3D12_CPU_DESCRIPTOR_HANDLE){rtv0.ptr + (size_t)(k) * rtv_step})
#define VIEW(at, k) ((D3D12_CPU_DESCRIPTOR_HANDLE){(at).ptr + (size_t)(k) * view_step})
    for (int k = 0; k < targets; k++)
        ID3D12Device_CreateRenderTargetView(d, texture(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET), NULL, RTV(k));
    ID3D12Device_CreateDepthStencilView(d, texture(DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE), NULL, dsv);
    for (int k = 0; k < tables; k++) {
        ID3D12Resource *t = texture(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        ID3D12Device_CreateShaderResourceView(d, t, NULL, VIEW(views0, k));
        ID3D12Device_CreateShaderResourceView(d, t, NULL, VIEW(staged0, k));
    }
    const int moved = IS("barriers") ? n : 0;
    ID3D12Resource **textures = calloc(moved + 1, sizeof *textures);
    for (int k = 0; k < moved; k++) textures[k] = texture(DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_GPU_VIRTUAL_ADDRESS *constants = calloc(addresses, sizeof *constants);
    for (int k = 0; k < addresses; k++) constants[k] = ID3D12Resource_GetGPUVirtualAddress(buffer(65536, D3D12_HEAP_TYPE_UPLOAD));
    if (IS("made")) for (int k = 0; k < n; k++) buffer(256, D3D12_HEAP_TYPE_UPLOAD);
    static const float quad[4][4] = {{-1, -1, 0, 1}, {-1, 1, 0, 1}, {1, -1, 0, 1}, {1, 1, 0, 1}};
    ID3D12Resource *vertices = buffer(sizeof quad, D3D12_HEAP_TYPE_UPLOAD), *copied = buffer(1 << 20, D3D12_HEAP_TYPE_DEFAULT), *from = buffer(1 << 20, D3D12_HEAP_TYPE_UPLOAD);
    ID3D12Resource *arguments = buffer(256, D3D12_HEAP_TYPE_UPLOAD), *results = buffer(8 * (n + 1), D3D12_HEAP_TYPE_READBACK);
    void *p;
    OK(ID3D12Resource_Map(vertices, 0, NULL, &p)); memcpy(p, quad, sizeof quad);
    const D3D12_DRAW_ARGUMENTS one = {4, 1, 0, 0};
    OK(ID3D12Resource_Map(arguments, 0, NULL, &p)); memcpy(p, &one, sizeof one);
    const D3D12_INDIRECT_ARGUMENT_DESC argument = {.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW};
    const D3D12_COMMAND_SIGNATURE_DESC sd = {sizeof one, 1, &argument, 0};
    ID3D12CommandSignature *signature;
    OK(ID3D12Device_CreateCommandSignature(d, &sd, NULL, &IID_ID3D12CommandSignature, (void **)&signature));
    const D3D12_QUERY_HEAP_DESC hd = {D3D12_QUERY_HEAP_TYPE_OCCLUSION, IS("queries") || IS("overlap") ? n : 1, 0};
    ID3D12QueryHeap *queries;
    OK(ID3D12Device_CreateQueryHeap(d, &hd, &IID_ID3D12QueryHeap, (void **)&queries));
    const int many = IS("lists") || IS("executes") ? n : 1;
    ID3D12CommandAllocator **allocators = calloc(2 * many, sizeof *allocators);
    ID3D12GraphicsCommandList **lists = calloc(2 * many, sizeof *lists);
    for (int k = 0; k < 2 * many; k++) {
        OK(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocators[k]));
        OK(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[k], NULL, &IID_ID3D12GraphicsCommandList, (void **)&lists[k]));
        OK(ID3D12GraphicsCommandList_Close(lists[k]));
    }
    const D3D12_VERTEX_BUFFER_VIEW stream = {ID3D12Resource_GetGPUVirtualAddress(vertices), sizeof quad, 16};
    const D3D12_VIEWPORT viewport = {0, 0, 16, 16, 0, 1};
    const D3D12_RECT scissor = {0, 0, 16, 16};
    const D3D12_CPU_DESCRIPTOR_HANDLE first = RTV(0);
    UINT64 value = 0, ends[2] = {0};
    double times[FRAMES], opened = 0, closed = 0;
    for (int frame = 0; frame < FRAMES; frame++) {
        const int side = frame % 2;
        while (ID3D12Fence_GetCompletedValue(fence) < ends[side]) { OK(ID3D12Device_GetDeviceRemovedReason(d)); usleep(20); }
        const double start = now();
        for (int m = 0; m < many; m++) {
            ID3D12GraphicsCommandList *l = lists[2 * m + side];
            OK(ID3D12CommandAllocator_Reset(allocators[2 * m + side]));
            OK(ID3D12GraphicsCommandList_Reset(l, allocators[2 * m + side], states[0]));
            ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
            ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &views);
            ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(l, 0, constants[0]);
            ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(l, 1, tables0);
            ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            ID3D12GraphicsCommandList_IASetVertexBuffers(l, 0, 1, &stream);
            ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
            ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
            ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &first, 0, &dsv);
#define DRAW() ID3D12GraphicsCommandList_DrawInstanced(l, 4, 1, 0, 0)
            if (many > 1 || IS("lists") || IS("executes")) for (int k = 0; k < 4; k++) DRAW();
            if (IS("targets")) for (int k = 0; k < n; k++) {
                const D3D12_CPU_DESCRIPTOR_HANDLE rtv = RTV(k);
                ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv, 0, &dsv);
                DRAW();
            }
            if (IS("addresses")) for (int k = 0; k < n; k++) { ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(l, 0, constants[k]); DRAW(); }
            if (IS("tables")) for (int k = 0; k < n; k++) {
                ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(l, 1, (D3D12_GPU_DESCRIPTOR_HANDLE){tables0.ptr + (UINT64)k * view_step});
                DRAW();
            }
            if (IS("states")) for (int k = 0; k < n; k++) { ID3D12GraphicsCommandList_SetPipelineState(l, states[k]); DRAW(); }
            if (IS("barriers")) for (int k = 0; k < 2 * n; k++) {
                const D3D12_RESOURCE_STATES a = D3D12_RESOURCE_STATE_RENDER_TARGET, b = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                const D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                    .Transition = {textures[k % n], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, k < n ? a : b, k < n ? b : a}};
                ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
            }
            if (IS("buffers")) for (int k = 0; k < n; k++) ID3D12GraphicsCommandList_CopyBufferRegion(l, copied, 256 * (k % 4096), from, 256 * (k % 4096), 256);
            if (IS("indirect")) for (int k = 0; k < n; k++) ID3D12GraphicsCommandList_ExecuteIndirect(l, signature, 1, arguments, 0, NULL, 0);
            if (IS("overlap")) {
                for (int k = 0; k < n; k++) {
                    ID3D12GraphicsCommandList_BeginQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, k);
                    DRAW();
                    if (k) ID3D12GraphicsCommandList_EndQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, k - 1);
                }
                ID3D12GraphicsCommandList_EndQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, n - 1);
                ID3D12GraphicsCommandList_ResolveQueryData(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 0, n, results, 0);
            }
            if (IS("queries")) {
                for (int k = 0; k < n; k++) {
                    ID3D12GraphicsCommandList_BeginQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, k);
                    DRAW();
                    ID3D12GraphicsCommandList_EndQuery(l, queries, D3D12_QUERY_TYPE_OCCLUSION, k);
                }
                ID3D12GraphicsCommandList_ResolveQueryData(l, queries, D3D12_QUERY_TYPE_OCCLUSION, 0, n, results, 0);
            }
            if (IS("descriptors")) for (int k = 0; k < n; k++)
                ID3D12Device_CopyDescriptorsSimple(d, 1, VIEW(views0, n + k), VIEW(staged0, k), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            if (IS("made")) for (int k = 0; k < 20; k++) ID3D12Resource_Release(buffer(65536, D3D12_HEAP_TYPE_UPLOAD));
            OK(ID3D12GraphicsCommandList_Close(l));
            if (IS("executes")) {
                ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList *const *)&l);
                OK(ID3D12CommandQueue_Signal(q, fence, ++value));
            }
        }
        if (!IS("executes")) {
            ID3D12CommandList **run = malloc(many * sizeof *run);
            for (int m = 0; m < many; m++) run[m] = (ID3D12CommandList *)lists[2 * m + side];
            ID3D12CommandQueue_ExecuteCommandLists(q, many, run);
            free(run);
            OK(ID3D12CommandQueue_Signal(q, fence, ++value));
        }
        ends[side] = value;
        times[frame] = now() - start;
        if (frame == WARM) opened = now();
        closed = now();
    }
    OK(ID3D12Device_GetDeviceRemovedReason(d));
    qsort(times + WARM, FRAMES - WARM, sizeof times[0], order);
    // From one frame to the next, the wait for the GPU included.
    fprintf(stderr, "%.1f\n", (closed - opened) / (FRAMES - WARM - 1));
    printf("%.1f\n", times[WARM + (FRAMES - WARM) / 2]);
    return 0;
}
