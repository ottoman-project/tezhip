// Multisample views (TEXTURE2DMS, TEXTURE2DMSARRAY) of textures of one sample on Metal: a shader's
// multisampled textures read their texels, sizes and one sample, and zeros outside, beside a 4x texture; with TEXTURE2D and
// TEXTURE2DARRAY views in their place, the same. The textures are filled through multisample render target views. Argument:
// tests/d3d11/one_sample.dxbc.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdlib.h>
#include "../d3d11/one_sample.h"
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

static ID3D12Device *d;
static ID3D12Resource *make(D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC *desc, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    ID3D12Resource *r = NULL;
    ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return r;
}

int main(int argc, char **argv) {
    EXPECT(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    static char code[65536];
    EXPECT(file);
    const size_t size = fread(code, 1, sizeof code, file);
    fclose(file);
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

    D3D12_DESCRIPTOR_RANGE ranges[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 3}};
    D3D12_ROOT_PARAMETER table = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, .DescriptorTable = {2, ranges}};
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 1, .pParameters = &table};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                            &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {code, size}};
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);

    // Each texel cleared by a rectangle of its own.
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 2, .Height = 2, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R32_FLOAT, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *plain = make(D3D12_HEAP_TYPE_DEFAULT, &td, D3D12_RESOURCE_STATE_RENDER_TARGET);
    td.DepthOrArraySize = 2;
    ID3D12Resource *layers = make(D3D12_HEAP_TYPE_DEFAULT, &td, D3D12_RESOURCE_STATE_RENDER_TARGET);
    td.DepthOrArraySize = 1;
    td.SampleDesc.Count = 4;
    ID3D12Resource *many = make(D3D12_HEAP_TYPE_DEFAULT, &td, D3D12_RESOURCE_STATE_RENDER_TARGET);
    EXPECT(plain && layers && many);
    D3D12_DESCRIPTOR_HEAP_DESC th = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 4};
    D3D12_DESCRIPTOR_HEAP_DESC vh = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 8,
                                     .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *targets = NULL, *views = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &th, &IID_ID3D12DescriptorHeap, (void **)&targets) == S_OK);
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &vh, &IID_ID3D12DescriptorHeap, (void **)&views) == S_OK);
    const UINT tstep = ID3D12Device_GetDescriptorHandleIncrementSize(d, th.Type);
    const UINT vstep = ID3D12Device_GetDescriptorHandleIncrementSize(d, vh.Type);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(targets);
    for (int t = 0; t < 4; t++, rtv.ptr += tstep) {
        D3D12_RENDER_TARGET_VIEW_DESC desc = {.Format = DXGI_FORMAT_R32_FLOAT, .ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS};
        if (t == 1 || t == 2) {
            desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY;
            desc.Texture2DMSArray = (D3D12_TEX2DMS_ARRAY_RTV){t - 1, 1};
        }
        ID3D12Device_CreateRenderTargetView(d, t == 0 ? plain : t == 3 ? many : layers, &desc, rtv);
        const float sevens[4] = {7, 7, 7, 7};
        if (t == 3) { ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, sevens, 0, NULL); continue; }
        for (int k = 0; k < 4; k++) {
            const float value[4] = {t == 0 ? plain_texels[k] : layer_texels[t - 1][k]};
            const D3D12_RECT rect = {k & 1, k >> 1, (k & 1) + 1, (k >> 1) + 1};
            ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, value, 1, &rect);
        }
    }
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 8 * WORDS, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *readback = make(D3D12_HEAP_TYPE_READBACK, &bd, D3D12_RESOURCE_STATE_COPY_DEST);
    bd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ID3D12Resource *words = make(D3D12_HEAP_TYPE_DEFAULT, &bd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    EXPECT(readback && words);
    ID3D12Resource *textures[3] = {plain, layers, many};
    D3D12_RESOURCE_BARRIER barriers[3];
    for (int k = 0; k < 3; k++)
        barriers[k] = (D3D12_RESOURCE_BARRIER){.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
            .Transition = {textures[k], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 3, barriers);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetPipelineState(l, pipeline);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &views);
    D3D12_CPU_DESCRIPTOR_HANDLE at = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(views);
    D3D12_GPU_DESCRIPTOR_HANDLE shown = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(views);
    for (int kind = 0; kind < 2; kind++) {
        D3D12_SHADER_RESOURCE_VIEW_DESC flat = {.Format = DXGI_FORMAT_R32_FLOAT, .ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS,
                                                .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING};
        D3D12_SHADER_RESOURCE_VIEW_DESC deep = flat;
        deep.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY;
        deep.Texture2DMSArray = (D3D12_TEX2DMS_ARRAY_SRV){0, 2};
        if (kind == 1) {
            flat.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            flat.Texture2D = (D3D12_TEX2D_SRV){.MipLevels = 1};
            deep.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            deep.Texture2DArray = (D3D12_TEX2D_ARRAY_SRV){.MipLevels = 1, .ArraySize = 2};
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                               .Buffer = {.FirstElement = (UINT64)kind * WORDS, .NumElements = WORDS, .Flags = D3D12_BUFFER_UAV_FLAG_RAW}};
        ID3D12Device_CreateShaderResourceView(d, plain, &flat, at); at.ptr += vstep;
        ID3D12Device_CreateShaderResourceView(d, layers, &deep, at); at.ptr += vstep;
        ID3D12Device_CreateShaderResourceView(d, many, NULL, at); at.ptr += vstep;
        ID3D12Device_CreateUnorderedAccessView(d, words, NULL, &ud, at); at.ptr += vstep;
        ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 0, shown); shown.ptr += 4 * vstep;
        ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
    }
    D3D12_RESOURCE_BARRIER copied = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
        .Transition = {words, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &copied);
    ID3D12GraphicsCommandList_CopyResource(l, readback, words);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    uint32_t *mapped = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&mapped) == S_OK);
    int wrong = 0;
    for (int kind = 0; kind < 2; kind++) {
        const int bad = wrong_words(mapped + kind * WORDS);
        printf("one_sample: %s views: %d wrong words\n", kind ? "plain" : "multisample", bad);
        wrong += bad;
    }
    return wrong != 0;
}
