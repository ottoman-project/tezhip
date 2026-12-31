#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../threads.h"
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

#include "tile.h"

struct ListThreads {
    ID3D12Device *device;
    ID3D12RootSignature *root;
    ID3D12PipelineState *pipeline;
    ID3D12Resource *buffer;
    _Atomic(D3D12_GPU_VIRTUAL_ADDRESS) address;
};

static int sharedLists(void *context) {
    struct ListThreads *work = context;
    // Race first publication, then check the same address while other threads record.
    D3D12_GPU_VIRTUAL_ADDRESS address = ID3D12Resource_GetGPUVirtualAddress(work->buffer);
    D3D12_GPU_VIRTUAL_ADDRESS expected = 0;
    EXPECT(address && (atomic_compare_exchange_strong(&work->address, &expected, address) || expected == address));
    for (unsigned i = 0; i < 128; ++i) {
        EXPECT(ID3D12Resource_GetGPUVirtualAddress(work->buffer) == address);
        ID3D12CommandAllocator *allocator = NULL;
        ID3D12GraphicsCommandList *list = NULL;
        EXPECT(ID3D12Device_CreateCommandAllocator(work->device, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                   &IID_ID3D12CommandAllocator, (void **)&allocator) == S_OK);
        EXPECT(ID3D12Device_CreateCommandList(work->device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator,
                                              work->pipeline, &IID_ID3D12GraphicsCommandList,
                                              (void **)&list) == S_OK);
        ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, work->root);
        EXPECT(ID3D12GraphicsCommandList_Close(list) == S_OK);
        /* The list keeps the allocator state alive after its public handle dies. */
        EXPECT(ID3D12CommandAllocator_Release(allocator) == 0);
        EXPECT(ID3D12GraphicsCommandList_Release(list) == 0);
    }
    // Each worker owns its textures, heaps and queue. Race publishing and copying
    // descriptors with other workers' submissions, then check every tile.
    if (scene_mode() == Batched) {
        for (unsigned i = 0; i < 4; ++i)
            EXPECT(renderTile(work->device, work->root, work->pipeline, NULL, 0, 256, 0) == 0);
    }
    return 0;
}

static D3D12_SHADER_BYTECODE load(const char *path) {
    D3D12_SHADER_BYTECODE result = {0};
    FILE *f = fopen(path, "rb");
    if (!f)
        return result;
    if (!fseek(f, 0, SEEK_END)) {
        long n = ftell(f);
        if (n > 0 && n <= 1048576 && !fseek(f, 0, SEEK_SET)) {
            void *p = malloc((size_t)n);
            if (p && fread(p, 1, (size_t)n, f) == (size_t)n) {
                result.pShaderBytecode = p;
                result.BytecodeLength = n;
            } else
                free(p);
        }
    }
    fclose(f);
    return result;
}
int main(int argc, char **argv) {
    EXPECT(argc >= 4 && argc <= 6);
    unsigned draws = argc >= 5 ? (unsigned)strtoul(argv[4], NULL, 10) : 256;
    EXPECT(draws >= 1 && draws <= 65536);
    D3D12_SHADER_BYTECODE rootBytes = load(argv[1]), vs = load(argv[2]), ps = load(argv[3]);
    EXPECT(rootBytes.BytecodeLength && vs.BytecodeLength && ps.BytecodeLength);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, rootBytes.pShaderBytecode, rootBytes.BytecodeLength - 1,
                                            &IID_ID3D12RootSignature, (void **)&root) == E_INVALIDARG &&
           !root);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, rootBytes.pShaderBytecode, rootBytes.BytecodeLength,
                                            &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    free((void *)rootBytes.pShaderBytecode);
    D3D12_INPUT_ELEMENT_DESC element = {"position",
                                        0,
                                        DXGI_FORMAT_R32G32_FLOAT,
                                        0,
                                        D3D12_APPEND_ALIGNED_ELEMENT,
                                        D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,
                                        0};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {0};
    desc.VS = vs;
    desc.PS = ps;
    desc.pRootSignature = root;
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable = TRUE;
    desc.SampleMask = ~0u;
    desc.SampleDesc.Count = 1;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.InputLayout = (D3D12_INPUT_LAYOUT_DESC){&element, 1};
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    ID3D12PipelineState *pipeline = NULL;
    element.SemanticIndex = 1;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &desc, &IID_ID3D12PipelineState, (void **)&pipeline) ==
               E_INVALIDARG &&
           !pipeline);
    element.SemanticIndex = 0;
    desc.PS = vs;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &desc, &IID_ID3D12PipelineState, (void **)&pipeline) ==
               E_INVALIDARG &&
           !pipeline);
    desc.PS = ps;
    EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &desc, &IID_ID3D12PipelineState, (void **)&pipeline) ==
               S_OK &&
           pipeline);
    if (getenv("TEZHIP_TEST_THREADS")) {
        ID3D12Resource *buffer = tileResource(d, 256, 0, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, FALSE);
        EXPECT(buffer);
        struct ListThreads work = {d, root, pipeline, buffer, 0};
        EXPECT(checkThreads(sharedLists, &work) == 0);
        EXPECT(ID3D12Resource_GetGPUVirtualAddress(buffer) == atomic_load(&work.address));
        ID3D12Resource_Release(buffer);
    }
    // A second pixel shader, for the materials scene, whose odd draws take it.
    ID3D12PipelineState *alternate = NULL;
    if (argc == 6) {
        desc.PS = load(argv[5]);
        EXPECT(desc.PS.BytecodeLength && ID3D12Device_CreateGraphicsPipelineState(d, &desc, &IID_ID3D12PipelineState,
                                                                                  (void **)&alternate) == S_OK);
        free((void *)desc.PS.pShaderBytecode);
    }
    EXPECT(scene_mode() != Materials || alternate);
    EXPECT(renderTile(d, root, pipeline, alternate, strstr(argv[1], "1_0") != NULL, draws, argc >= 5) == 0);
    if (alternate) ID3D12PipelineState_Release(alternate);
    free((void *)vs.pShaderBytecode);
    free((void *)ps.pShaderBytecode);
    ID3D12Device *parent = NULL;
    EXPECT(ID3D12PipelineState_GetDevice(pipeline, &IID_ID3D12Device, (void **)&parent) == S_OK && parent == d);
    ID3D12Device_Release(parent);
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *list = NULL;
    EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator,
                                               (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, a, pipeline,
                                          &IID_ID3D12GraphicsCommandList, (void **)&list) == S_OK);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, root);
    EXPECT(ID3D12GraphicsCommandList_Close(list) == S_OK);
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(list, a, NULL) == S_OK);
    ID3D12GraphicsCommandList_SetPipelineState(list, pipeline);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, root);
    ID3D12RootSignature_Release(root);
    ID3D12PipelineState_Release(pipeline);
    EXPECT(ID3D12GraphicsCommandList_Close(list) == S_OK);
    ID3D12GraphicsCommandList_Release(list);
    ID3D12CommandAllocator_Release(a);
    EXPECT(ID3D12Device_GetDeviceRemovedReason(d) == S_OK && ID3D12Device_Release(d) == 0);
    return 0;
}
