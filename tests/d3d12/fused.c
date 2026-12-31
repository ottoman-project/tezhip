// Multiplies and adds that Metal may fuse: in compute and pixel programs they round once together
// where the program allows it, and twice where its results are precise or a pixel program writes its depth. DXBC and DXIL.
// On host Vulkan mad and the dot products round once in every program, and separate multiplies and adds twice in precise ones.
// Arguments: the vertex programs in DXIL and DXBC; pairs of programs, one fused and one not (fused.py); then a long program,
// past the 1,300 or so instructions Rumi once took.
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

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 256, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = flags};
    ID3D12Resource *r = NULL;
    HRESULT made = ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return made == S_OK ? r : NULL;
}

static size_t read(const char *path, char *into, size_t room) {
    FILE *file = fopen(path, "rb");
    size_t size = file ? fread(into, 1, room, file) : 0;
    if (file) fclose(file);
    return size;
}

int main(int argc, char **argv) {
    EXPECT(argc >= 6 && argc % 2 == 0);
    static char cover[2][1 << 14];
    const size_t covers[2] = {read(argv[1], cover[0], sizeof cover[0]), read(argv[2], cover[1], sizeof cover[1])};
    EXPECT(covers[0] && covers[1]);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_ROOT_PARAMETER parameters[2] = {{.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV}, {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV}};
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 2, .pParameters = parameters};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature,
                                            (void **)&root) == S_OK);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    ID3D12Resource *input = buffer(d, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *output = buffer(d, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(input && output && readback);
    const float left = 0x1p-24f, c = 1 + 0x1p-11f, values[8] = {1 + 0x1p-12f, 1 + 0x1p-12f, c, -c, 1, 3, 5, 7};
    void *mapped = NULL;
    EXPECT(ID3D12Resource_Map(input, 0, NULL, &mapped) == S_OK);
    memcpy(mapped, values, sizeof values);
    // The depth target of the pixel programs that write it.
    D3D12_HEAP_PROPERTIES local = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC dd = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 1, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
                              .Format = DXGI_FORMAT_D32_FLOAT, .SampleDesc = {1, 0}, .Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL};
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV, .NumDescriptors = 1};
    ID3D12Resource *target = NULL;
    ID3D12DescriptorHeap *heap = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &local, D3D12_HEAP_FLAG_NONE, &dd, D3D12_RESOURCE_STATE_DEPTH_WRITE, NULL, &IID_ID3D12Resource,
                                                (void **)&target) == S_OK);
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&heap) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE dsv;
    dsv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    ID3D12Device_CreateDepthStencilView(d, target, NULL, dsv);
    const char *route = getenv("TEZHIP_D3D12_TARGET");
    const int vulkan = route && strcmp(route, "vulkan") == 0;
    int bad = 0;
    for (int k = 3; k < argc; ++k) {
        static char code[1 << 17];
        size_t size = read(argv[k], code, sizeof code);
        EXPECT(size);
        const int old = strstr(argv[k], ".dxbc") != NULL, depth = strstr(argv[k], ".depth.") != NULL;
        const int pixel = depth || strstr(argv[k], ".pixel") != NULL;
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {code, size}};
        ID3D12PipelineState *pipeline = NULL;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC gd = {.pRootSignature = root, .VS = {cover[old], covers[old]}, .PS = {code, size},
            .SampleMask = ~0u, .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE},
            .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
            .DSVFormat = depth ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_UNKNOWN, .SampleDesc = {1, 0}};
        if (pixel) EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &gd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
        else EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
        EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK && ID3D12GraphicsCommandList_Reset(l, a, pipeline) == S_OK);
        ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
        ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(l, 0, ID3D12Resource_GetGPUVirtualAddress(input));
        ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 1, ID3D12Resource_GetGPUVirtualAddress(output));
        D3D12_RESOURCE_BARRIER to = {.Transition = {output, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}};
        D3D12_RESOURCE_BARRIER back = {.Transition = {output, 0, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS}};
        if (pixel) {
            const D3D12_VIEWPORT viewport = {0, 0, 1, 1, 0, 1};
            const D3D12_RECT scissor = {0, 0, 1, 1};
            ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
            ID3D12GraphicsCommandList_SetGraphicsRootShaderResourceView(l, 0, ID3D12Resource_GetGPUVirtualAddress(input));
            ID3D12GraphicsCommandList_SetGraphicsRootUnorderedAccessView(l, 1, ID3D12Resource_GetGPUVirtualAddress(output));
            if (depth) ID3D12GraphicsCommandList_OMSetRenderTargets(l, 0, NULL, FALSE, &dsv);
            ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
            ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
            ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ID3D12GraphicsCommandList_DrawInstanced(l, 3, 1, 0, 0);
        } else {
            ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
        }
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &to);
        ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, output, 0, 64);
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &back);
        EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
        ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l);
        EXPECT(ID3D12CommandQueue_Signal(q, f, (UINT64)k) == S_OK && ID3D12Fence_SetEventOnCompletion(f, (UINT64)k, NULL) == S_OK);
        const float *got = NULL;
        EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&got) == S_OK);
        float once = k % 2 ? left : 0;
        const float want[7] = {once, once, -once, once, 22, -8, once};
        if (k == argc - 1 && got[0] != 5400) {
            fprintf(stderr, "%s: %g, expected 5400\n", argv[k], got[0]);
            bad = 1;
        }
        for (int i = 0; i < 7 && k < argc - 1; ++i) {
            if (vulkan && (i == 3 || i == 6) && got[i] != left) {
                fprintf(stderr, "%s: result %d is %g, expected %g\n", argv[k], i, got[i], left);
                bad = 1;
                continue;
            }
            // DXBC's separate multiplies and adds, whose swizzles come between, need not be: fxc joins those it may itself.
            if (got[i] == want[i] || (i < 3 && got[i] == 0 && old)) continue;
            // Separate ones that are not precise, host Vulkan's driver joins as it likes, and vkd3d's compiler writes mad for some.
            if (vulkan && (i == 3 || i == 6 ? got[i] == left : i < 3 && (got[i] == 0 || got[i] == left || got[i] == -left) && (k % 2 || depth || old)))
                continue;
            fprintf(stderr, "%s: result %d is %g, expected %g\n", argv[k], i, got[i], want[i]);
            bad = 1;
        }
        ID3D12Resource_Unmap(readback, 0, NULL);
        ID3D12PipelineState_Release(pipeline);
    }
    EXPECT(!bad);
    printf("fused: ok\n");
    return 0;
}
