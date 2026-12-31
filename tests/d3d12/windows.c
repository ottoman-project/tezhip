// Buffer windows on Metal and Vulkan (tests/d3d11/windows.hlsl): as tests/d3d11/windows.c, through views in a
// descriptor heap. The --rgb32 variant checks typed buffer reads at a nonzero first element.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdlib.h>
#include <string.h>
#include "../d3d11/windows.h"
#define EXPECT(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static uint32_t typed_word(uint32_t i) {
    // Normal floats of alternating sign, with distinct low bits for every component.
    return 0x3f800000u | ((i & 1u) << 31) | (i * 257u);
}

int main(int argc, char **argv) {
    const int nulls = argc == 3 && !strcmp(argv[2], "--null");
    const int typed = nulls || (argc == 3 && !strcmp(argv[2], "--rgb32"));
    EXPECT(argc == 2 || typed);
    FILE *file = fopen(argv[1], "rb");
    static char code[65536];
    EXPECT(file);
    const size_t size = fread(code, 1, sizeof code, file);
    fclose(file);
    ID3D12Device *d = NULL;
    ID3D12CommandQueue *q = NULL;
    ID3D12Fence *f = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    EXPECT(D3D12CreateDevice(NULL, typed ? TEZHIP_D3D12_FEATURE_LEVEL : D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&d) == S_OK);
    const DXGI_FORMAT triples[] = {DXGI_FORMAT_R32G32B32_FLOAT, DXGI_FORMAT_R32G32B32_UINT, DXGI_FORMAT_R32G32B32_SINT};
    const DXGI_FORMAT quads[] = {DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32G32B32A32_UINT, DXGI_FORMAT_R32G32B32A32_SINT};
    int rgb = 0;
    if (typed) {
        for (int k = 0; k < 3; k++) {
            D3D12_FEATURE_DATA_FORMAT_SUPPORT s = {.Format = triples[k]};
            EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_FORMAT_SUPPORT, &s, sizeof s) == S_OK);
            if (!k) rgb = !!(s.Support1 & D3D12_FORMAT_SUPPORT1_BUFFER);
            EXPECT(!!(s.Support1 & D3D12_FORMAT_SUPPORT1_BUFFER) == rgb);
            EXPECT(!!(s.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD) == rgb);
            EXPECT(!(s.Support1 & (D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW)));
        }
        const char *required = getenv("TEZHIP_EXPECT_RGB32_SRV");
        if (required && !strcmp(required, "1")) EXPECT(rgb);
    }
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    D3D12_DESCRIPTOR_RANGE ranges[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 3, 0, 0, 3}};
    // The typed readback only uses u0. Keep it first and map t0..t2 after it.
    if (typed) {
        ranges[0].OffsetInDescriptorsFromTableStart = 1;
        ranges[1].NumDescriptors = 1;
        ranges[1].OffsetInDescriptorsFromTableStart = 0;
    }
    D3D12_ROOT_PARAMETER table = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, .DescriptorTable = {2, ranges}};
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 1, .pParameters = &table};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    ID3D12PipelineState *pipeline = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {code, size}};
    EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    // One buffer of each kind: the words read (upload), the words written (default), and their copy (readback).
    ID3D12Resource *buffers[3];
    for (int k = 0; k < 3; k++) {
        D3D12_HEAP_PROPERTIES heap = {.Type = k == 0 ? D3D12_HEAP_TYPE_UPLOAD : k == 1 ? D3D12_HEAP_TYPE_DEFAULT : D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 4 * (RESULT_WORDS + 80), .Height = 1, .DepthOrArraySize = 1,
                                  .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
                                  .Flags = k == 1 ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE};
        const D3D12_RESOURCE_STATES state = k == 0 ? D3D12_RESOURCE_STATE_GENERIC_READ : k == 1 ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_COPY_DEST;
        EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &bd, state, NULL, &IID_ID3D12Resource, (void **)&buffers[k]) == S_OK);
    }
    uint32_t *words = NULL;
    EXPECT(ID3D12Resource_Map(buffers[0], 0, NULL, (void **)&words) == S_OK);
    for (uint32_t k = 0; k < 40; k++) words[k] = typed ? typed_word(k) : (k < 10 ? k + 1 : 9999);
    ID3D12Resource_Unmap(buffers[0], 0, NULL);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = typed ? 4 : 6, .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *views = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&views) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE at = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(views);
    const UINT step = ID3D12Device_GetDescriptorHandleIncrementSize(d, hd.Type);
    const D3D12_CPU_DESCRIPTOR_HANDLE start = at;
    if (typed) at.ptr += step;
    for (int k = 0; k < 3; k++, at.ptr += step) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {.Format = k ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D12_SRV_DIMENSION_BUFFER,
            .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
            .Buffer = {.NumElements = k ? 2 : 10, .StructureByteStride = k ? 20 : 0, .Flags = k ? D3D12_BUFFER_SRV_FLAG_NONE : D3D12_BUFFER_SRV_FLAG_RAW}};
        if (typed) {
            sd.Format = rgb ? triples[k] : quads[k];
            sd.Buffer = (D3D12_BUFFER_SRV){.FirstElement = 1, .NumElements = 8};
        }
        ID3D12Device_CreateShaderResourceView(d, buffers[0], &sd, at);
        // Keep t0 live. Replace t1 in place and t2 via a CPU-only heap whose
        // source slot also previously held a live descriptor.
        if (nulls && k == 1) ID3D12Device_CreateShaderResourceView(d, NULL, &sd, at);
        if (nulls && k == 2) {
            D3D12_DESCRIPTOR_HEAP_DESC cpu = {.Type = hd.Type, .NumDescriptors = 1};
            ID3D12DescriptorHeap *source = NULL;
            EXPECT(ID3D12Device_CreateDescriptorHeap(d, &cpu, &IID_ID3D12DescriptorHeap, (void **)&source) == S_OK);
            D3D12_CPU_DESCRIPTOR_HANDLE slot = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(source);
            ID3D12Device_CreateShaderResourceView(d, buffers[0], &sd, slot);
            ID3D12Device_CreateShaderResourceView(d, NULL, &sd, slot);
            ID3D12Device_CopyDescriptorsSimple(d, 1, at, slot, hd.Type);
            ID3D12DescriptorHeap_Release(source);
        }
    }
    // The results' 128 words, then 40 for each written buffer (a structured view's first element a multiple of 20 bytes in).
    const UINT64 starts[3] = {0, RESULT_WORDS, RESULT_WORDS + 42};
    if (typed) at = start;
    for (int k = 0; k < (typed ? 1 : 3); k++, at.ptr += step) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {.Format = k < 2 ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
            .Buffer = {.FirstElement = k < 2 ? starts[k] : starts[k] / 5, .NumElements = k == 0 ? RESULT_WORDS : k == 1 ? 10 : 2, .StructureByteStride = k < 2 ? 0 : 20,
                       .Flags = k < 2 ? D3D12_BUFFER_UAV_FLAG_RAW : D3D12_BUFFER_UAV_FLAG_NONE}};
        ID3D12Device_CreateUnorderedAccessView(d, buffers[1], NULL, &ud, at);
    }
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetPipelineState(l, pipeline);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &views);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 0, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(views));
    ID3D12GraphicsCommandList_Dispatch(l, 8, 1, 1);
    D3D12_RESOURCE_BARRIER copied = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
        .Transition = {buffers[1], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &copied);
    ID3D12GraphicsCommandList_CopyResource(l, buffers[2], buffers[1]);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    const uint32_t *read = NULL;
    EXPECT(ID3D12Resource_Map(buffers[2], 0, NULL, (void **)&read) == S_OK);
    int wrong = 0;
    if (typed) {
        // Use four-component views as a control on hosts without native RGB32.
        for (int k = 0; k < 3; k++) for (int i = 0; i < 8; i++) for (int c = 0; c < 3; c++) {
            uint32_t expected = nulls && k ? 0 : typed_word((i + 1) * (rgb ? 3 : 4) + c);
            if (read[24 * k + 3 * i + c] != expected) {
                if (wrong < 4) fprintf(stderr, "t%d[%d][%d] = %08x expected %08x\n", k, i, c,
                    read[24 * k + 3 * i + c], expected);
                wrong++;
            }
        }
        printf("%s typed SRVs, 72 words checked\n", rgb ? "RGB32" : "RGBA32 control");
    } else wrong = wrong_windows(read, read + starts[1], read + starts[2]);
    // Nothing past the views (new committed buffers are zero).
    for (int k = RESULT_WORDS + 10; k < RESULT_WORDS + 80; k++)
        if ((k < RESULT_WORDS + 42 || k >= RESULT_WORDS + 52) && read[k]) { fprintf(stderr, "word %d written\n", k); wrong++; }
    printf("windows: %d wrong\n", wrong);
    ID3D12Resource_Unmap(buffers[2], 0, NULL);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    ID3D10Blob_Release(blob);
    ID3D12DescriptorHeap_Release(views);
    for (int k = 0; k < 3; k++) ID3D12Resource_Release(buffers[k]);
    EXPECT(ID3D12Device_Release(d) == 0);
    return wrong != 0;
}
