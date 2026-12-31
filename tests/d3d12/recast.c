// A typeless multisampled texture's views in several formats. Metal keeps one
// without pixel format views until a view asks for another format than its first, and then moves it to another texture. Here that
// comes at the worst time: the texture has contents, a queue blocked by a fence holds work that reads it, a list recorded before
// writes it, and descriptors of it lie in both kinds of heap. Every read must be what Direct3D gives. Also: sRGB and linear views
// of each other, a clear value in another format than the image's own, and two textures moving one after the other.
// Argument: recast.dxil.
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

enum { RESULTS = 12, STRIDE = 48 };
static ID3D12Device *d;
static ID3D12DescriptorHeap *rtvs, *cpu, *gpu;
static ID3D12RootSignature *root;
static ID3D12PipelineState *pipeline;
static ID3D12Resource *output;
static D3D12_CPU_DESCRIPTOR_HANDLE at(ID3D12DescriptorHeap *heap, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT k) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    h.ptr += (SIZE_T)k * ID3D12Device_GetDescriptorHandleIncrementSize(d, type);
    return h;
}
static D3D12_CPU_DESCRIPTOR_HANDLE rtv(UINT k) { return at(rtvs, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, k); }
static D3D12_CPU_DESCRIPTOR_HANDLE view(ID3D12DescriptorHeap *heap, UINT k) { return at(heap, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, k); }
static ID3D12DescriptorHeap *heap(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, D3D12_DESCRIPTOR_HEAP_FLAGS flags) {
    D3D12_DESCRIPTOR_HEAP_DESC desc = {.Type = type, .NumDescriptors = count, .Flags = flags};
    ID3D12DescriptorHeap *made = NULL;
    return ID3D12Device_CreateDescriptorHeap(d, &desc, &IID_ID3D12DescriptorHeap, (void **)&made) == S_OK ? made : NULL;
}
static ID3D12Resource *buffer(D3D12_HEAP_TYPE type, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = RESULTS * STRIDE, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = flags};
    ID3D12Resource *r = NULL;
    return ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r) == S_OK ? r : NULL;
}
static ID3D12Resource *texture(DXGI_FORMAT format, DXGI_FORMAT hint) {
    D3D12_HEAP_PROPERTIES local = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 64, .Height = 48, .DepthOrArraySize = 1, .MipLevels = 1,
                                .Format = format, .SampleDesc = {4, 0}, .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    D3D12_CLEAR_VALUE clear = {.Format = hint};
    ID3D12Resource *r = NULL;
    HRESULT made = ID3D12Device_CreateCommittedResource(d, &local, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                        hint ? &clear : NULL, &IID_ID3D12Resource, (void **)&r);
    return made == S_OK ? r : NULL;
}
static void target_view(ID3D12Resource *r, DXGI_FORMAT format, UINT k) {
    D3D12_RENDER_TARGET_VIEW_DESC desc = {.Format = format, .ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS};
    ID3D12Device_CreateRenderTargetView(d, r, &desc, rtv(k));
}
static void shader_view(ID3D12Resource *r, DXGI_FORMAT format, D3D12_CPU_DESCRIPTOR_HANDLE to) {
    D3D12_SHADER_RESOURCE_VIEW_DESC desc = {.Format = format, .ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS,
                                            .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING};
    ID3D12Device_CreateShaderResourceView(d, r, &desc, to);
}
static void turn(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b = {.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}
// Clears `r` through RTV `k` and leaves it readable; reads the three views from GPU heap entry `table` on into result `n`.
static void clear(ID3D12GraphicsCommandList *l, ID3D12Resource *r, UINT k, const float *color) {
    turn(l, r, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv(k), color, 0, NULL);
    turn(l, r, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
}
static void look(ID3D12GraphicsCommandList *l, UINT table, UINT n) {
    D3D12_GPU_DESCRIPTOR_HANDLE h = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(gpu);
    h.ptr += (UINT64)table * ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &gpu);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetPipelineState(l, pipeline);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 0, h);
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 1, ID3D12Resource_GetGPUVirtualAddress(output) + n * STRIDE);
    ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
}
static void copy_view(UINT to, UINT from) {
    ID3D12Device_CopyDescriptorsSimple(d, 1, view(gpu, to), view(cpu, from), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
}

int main(int argc, char **argv) {
    EXPECT(argc == 2);
    static char code[1 << 14];
    FILE *file = fopen(argv[1], "rb");
    EXPECT(file);
    size_t size = fread(code, 1, sizeof code, file);
    fclose(file);
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_DESCRIPTOR_RANGE range = {.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV, .NumDescriptors = 3};
    D3D12_ROOT_PARAMETER parameters[2] = {{.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, .DescriptorTable = {1, &range}},
                                          {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV}};
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 2, .pParameters = parameters};
    ID3DBlob *blob = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature,
                                            (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {code, size}};
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12GraphicsCommandList *l[4] = {0};
    ID3D12Fence *gate = NULL, *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&gate) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    rtvs = heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 8, D3D12_DESCRIPTOR_HEAP_FLAG_NONE);
    cpu = heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 8, D3D12_DESCRIPTOR_HEAP_FLAG_NONE);
    gpu = heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 32, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE);
    output = buffer(D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource *readback = buffer(D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(rtvs && cpu && gpu && output && readback);

    const DXGI_FORMAT half = DXGI_FORMAT_R16G16B16A16_FLOAT, words = DXGI_FORMAT_R16G16B16A16_UINT;
    ID3D12Resource *t[2] = {texture(DXGI_FORMAT_R16G16B16A16_TYPELESS, half), texture(DXGI_FORMAT_R16G16B16A16_TYPELESS, 0)};
    ID3D12Resource *odd = texture(DXGI_FORMAT_R16G16B16A16_TYPELESS, words), *color = texture(DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    EXPECT(t[0] && t[1] && odd && color);
    for (UINT k = 0; k < 2; ++k) {
        target_view(t[k], half, k);
        shader_view(t[k], half, view(cpu, k));
    }
    // Tables of three entries, the integer view last: 0 and 3 written before any view of another format.
    for (UINT k = 0; k < 2; ++k) {
        shader_view(t[k], half, view(gpu, 3 * k));
        copy_view(3 * k + 1, k);
        shader_view(NULL, words, view(gpu, 3 * k + 2));
    }
    const float first[4] = {0.25f, 0.5f, 1, 2}, second[4] = {4, 0.125f, 8, 0.75f}, bits[4] = {0x3800, 0x3c00, 0x4000, 0x3400};
    ID3D12CommandAllocator *allocators[4] = {0};
    for (UINT k = 0; k < 4; ++k) {
        EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&allocators[k]) == S_OK);
        EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, allocators[k], NULL, &IID_ID3D12GraphicsCommandList, (void **)&l[k]) == S_OK);
    }
    // The first list fills both and reads them, behind a fence.
    for (UINT k = 0; k < 2; ++k) {
        ID3D12GraphicsCommandList_ClearRenderTargetView(l[0], rtv(k), first, 0, NULL);
        turn(l[0], t[k], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        look(l[0], 3 * k, k);
    }
    EXPECT(ID3D12GraphicsCommandList_Close(l[0]) == S_OK);
    EXPECT(ID3D12CommandQueue_Wait(q, gate, 1) == S_OK);
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l[0]);
    // The second, recorded before the other formats too: what the first left, then other contents.
    for (UINT k = 0; k < 2; ++k) {
        look(l[1], 3 * k, 2 + k);
        clear(l[1], t[k], k, second);
        look(l[1], 6 + 3 * k, 4 + k);
    }
    EXPECT(ID3D12GraphicsCommandList_Close(l[1]) == S_OK);
    // The integer views; the tables that have them take the float ones from the CPU heap.
    for (UINT k = 0; k < 2; ++k) {
        shader_view(t[k], words, view(cpu, 2 + k));
        copy_view(6 + 3 * k, k);
        shader_view(t[k], half, view(gpu, 6 + 3 * k + 1));
        copy_view(6 + 3 * k + 2, 2 + k);
        target_view(t[k], words, 2 + k);
    }
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l[1]);
    // The third writes integers, which the float views read.
    clear(l[2], t[0], 2, bits);
    look(l[2], 6, 6);
    // A texture whose clear value is in another format, and one written as sRGB and read as linear.
    target_view(odd, words, 4);
    shader_view(odd, half, view(gpu, 12));
    shader_view(odd, half, view(gpu, 13));
    shader_view(odd, words, view(gpu, 14));
    ID3D12GraphicsCommandList_ClearRenderTargetView(l[2], rtv(4), bits, 0, NULL);
    turn(l[2], odd, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    look(l[2], 12, 7);
    const float middle[4] = {0.5f, 0, 1, 128 / 255.0f};   // alpha not halfway between two bytes, which GPUs round either way
    target_view(color, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 5);
    shader_view(color, DXGI_FORMAT_R8G8B8A8_UNORM, view(gpu, 15));
    shader_view(color, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, view(gpu, 16));
    shader_view(NULL, words, view(gpu, 17));
    ID3D12GraphicsCommandList_ClearRenderTargetView(l[2], rtv(5), middle, 0, NULL);
    turn(l[2], color, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    look(l[2], 15, 8);
    EXPECT(ID3D12GraphicsCommandList_Close(l[2]) == S_OK);
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l[2]);
    // The sRGB one with integers too: its sRGB target moves with it.
    shader_view(color, DXGI_FORMAT_R8G8B8A8_UINT, view(gpu, 20));
    shader_view(color, DXGI_FORMAT_R8G8B8A8_UNORM, view(gpu, 18));
    shader_view(color, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, view(gpu, 19));
    look(l[3], 18, 9);
    const float light[4] = {1, 0.5f, 0, 1};
    clear(l[3], color, 5, light);
    look(l[3], 18, 10);
    look(l[3], 15, 11);
    turn(l[3], output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    ID3D12GraphicsCommandList_CopyResource(l[3], readback, output);
    EXPECT(ID3D12GraphicsCommandList_Close(l[3]) == S_OK);
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l[3]);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_GetCompletedValue(f) == 0);
    EXPECT(ID3D12Fence_Signal(gate, 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    const float written[4] = {0.5f, 1, 2, 0.25f};
    const float linear[4] = {188 / 255.0f, 0, 1, 128 / 255.0f}, decoded[4] = {0.5029f, 0, 1, 128 / 255.0f};
    const float lit[4] = {1, 188 / 255.0f, 0, 1}, lit_decoded[4] = {1, 0.5029f, 0, 1};
    const UINT none[4] = {0}, second_bits[4] = {0x4400, 0x3000, 0x4800, 0x3a00}, written_bits[4] = {0x3800, 0x3c00, 0x4000, 0x3400};
    const UINT color_bytes[4] = {188, 0, 255, 128}, lit_bytes[4] = {255, 188, 0, 255};
    const struct { const float *f, *g; const UINT *u; } want[RESULTS] = {
        {first, first, none}, {first, first, none}, {first, first, none}, {first, first, none}, {second, second, second_bits}, {second, second, second_bits},
        {written, written, written_bits}, {written, written, written_bits}, {linear, decoded, none}, {linear, decoded, color_bytes},
        {lit, lit_decoded, lit_bytes}, {lit, lit_decoded, none}};
    const uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    int bad = 0;
    for (int n = 0; n < RESULTS; ++n) {
        const float *got = (const float *)(bytes + n * STRIDE);
        const UINT *integers = (const UINT *)(got + 8);
        for (int c = 0; c < 4; ++c) {
            if (fabsf(got[c] - want[n].f[c]) <= 0.005f && fabsf(got[4 + c] - want[n].g[c]) <= 0.005f && integers[c] == want[n].u[c]) continue;
            fprintf(stderr, "read %d component %d: %g %g %#x, expected %g %g %#x\n", n, c, got[c], got[4 + c], integers[c], want[n].f[c], want[n].g[c],
                    want[n].u[c]);
            bad = 1;
        }
    }
    ID3D12Resource_Unmap(readback, 0, NULL);
    EXPECT(!bad);
    for (UINT k = 0; k < 4; ++k) {
        ID3D12GraphicsCommandList_Release(l[k]);
        ID3D12CommandAllocator_Release(allocators[k]);
    }
    ID3D12Resource *resources[] = {t[0], t[1], odd, color, output, readback};
    for (UINT k = 0; k < 6; ++k) ID3D12Resource_Release(resources[k]);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12DescriptorHeap_Release(cpu);
    ID3D12DescriptorHeap_Release(gpu);
    ID3D12Fence_Release(gate);
    ID3D12Fence_Release(f);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    ID3D10Blob_Release(blob);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("recast: ok\n");
    return 0;
}
