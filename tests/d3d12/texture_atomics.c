// The same RG32_UINT UAV through a normal uint2 store and a 64-bit atomic maximum.
// --bgra checks format support and byte order on the same descriptor copy path.
// TEZHIP_EXPECT_IMAGE_ATOMICS=1 requires the native Vulkan operation to run.
// --buffers checks typed UAVs. TEZHIP_EXPECT_RAW_R32_UAV=1 also requires a
// raw byte-address operation through the copied R32_UINT descriptor.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPECT(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static HRESULT pipeline(ID3D12Device *device, ID3D12RootSignature *root, const char *path, ID3D12PipelineState **out) {
    unsigned char bytes[8192];
    FILE *file = fopen(path, "rb");
    if (!file) return E_FAIL;
    size_t size = fread(bytes, 1, sizeof bytes, file);
    fclose(file);
    if (!size || size == sizeof bytes) return E_FAIL;
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {.pRootSignature = root, .CS = {bytes, size}};
    return ID3D12Device_CreateComputePipelineState(device, &desc, &IID_ID3D12PipelineState, (void **)out);
}

static ID3D12Resource *resource(ID3D12Device *d, const D3D12_RESOURCE_DESC *desc, int readback) {
    D3D12_HEAP_PROPERTIES heap = {.Type = readback ? D3D12_HEAP_TYPE_READBACK : D3D12_HEAP_TYPE_DEFAULT,
                                  .CreationNodeMask = 1, .VisibleNodeMask = 1};
    ID3D12Resource *r = NULL;
    D3D12_RESOURCE_STATES state = readback ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (FAILED(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, desc, state, NULL, &IID_ID3D12Resource, (void **)&r)))
        return NULL;
    return r;
}

int main(int argc, char **argv) {
    const int buffers = argc == 4 && !strcmp(argv[3], "--buffers");
    EXPECT(argc == 3 || buffers);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    const int bgra = !strcmp(argv[2], "--bgra");
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    if (bgra) {
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,
                                        DXGI_FORMAT_B8G8R8X8_UNORM, DXGI_FORMAT_B8G8R8A8_TYPELESS};
        int stores = 0;
        for (unsigned i = 0; i < sizeof formats / sizeof formats[0]; ++i) {
            D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {.Format = formats[i]};
            EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof support) == S_OK);
            int typed = !!(support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW);
            EXPECT(typed == !!(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE));
            EXPECT(!(support.Support2 & (D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD | D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_ADD)));
            if (!i) stores = typed;
            else EXPECT(!typed);
        }
        const char *required = getenv("TEZHIP_EXPECT_BGRA_STORE");
        if ((target && !strcmp(target, "metal")) || (required && !strcmp(required, "1"))) EXPECT(stores);
        if (!stores) {
            puts("BGRA8 typed stores unavailable");
            EXPECT(ID3D12Device_Release(d) == 0);
            return 0;
        }
    }
    D3D12_ROOT_SIGNATURE_DESC rd = {.Flags = D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                            &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    ID3D10Blob_Release(blob);

    ID3D12PipelineState *seed = NULL, *wide = NULL;
    EXPECT(pipeline(d, root, argv[1], &seed) == S_OK && seed);
    if (buffers) {
        const char *required = getenv("TEZHIP_EXPECT_RAW_R32_UAV");
        if (required && !strcmp(required, "1")) EXPECT(pipeline(d, root, argv[2], &wide) == S_OK && wide);
    } else if (!bgra) {
        HRESULT hr = pipeline(d, root, argv[2], &wide);
        EXPECT((hr == S_OK && wide) || (hr == DXGI_ERROR_UNSUPPORTED && !wide));
        const char *required = getenv("TEZHIP_EXPECT_IMAGE_ATOMICS");
        if (required && !strcmp(required, "1")) EXPECT(wide);
        if (target && !strcmp(target, "metal")) EXPECT(!wide);
    }

    enum { width = 32 };
    D3D12_RESOURCE_DESC texture = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = width, .Height = 1,
        .DepthOrArraySize = 1, .MipLevels = 1, .Format = bgra ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R32G32_UINT, .SampleDesc = {1, 0},
        .Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
    D3D12_RESOURCE_DESC buffer = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 1024, .Height = 1,
        .DepthOrArraySize = 1, .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    if (buffers) {
        texture = buffer;
        texture.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    }
    ID3D12Resource *image = resource(d, &texture, 0), *decoy = resource(d, &texture, 0), *readback = resource(d, &buffer, 1);
    EXPECT(image && decoy && readback);

    // Give the first alias in each heap a different owner. Overwrite the source
    // and free it before the GPU reads the copy. Both views must still name image.
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 2};
    ID3D12DescriptorHeap *cpu = NULL, *gpu = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&cpu) == S_OK);
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&gpu) == S_OK);
    UINT step = ID3D12Device_GetDescriptorHandleIncrementSize(d, hd.Type);
    D3D12_CPU_DESCRIPTOR_HANDLE src = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(cpu);
    D3D12_CPU_DESCRIPTOR_HANDLE second = {src.ptr + step};
    D3D12_CPU_DESCRIPTOR_HANDLE dst = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(gpu);
    D3D12_CPU_DESCRIPTOR_HANDLE other = {dst.ptr + step};
    D3D12_UNORDERED_ACCESS_VIEW_DESC r32 = {.Format = DXGI_FORMAT_R32_UINT, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
        .Buffer = {.FirstElement = 4, .NumElements = 48}};
    D3D12_UNORDERED_ACCESS_VIEW_DESC r16 = {.Format = DXGI_FORMAT_R16_UINT, .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
        .Buffer = {.FirstElement = 128, .NumElements = 32}};
    const D3D12_UNORDERED_ACCESS_VIEW_DESC *primary = buffers ? &r32 : NULL;
    ID3D12Device_CreateUnorderedAccessView(d, image, NULL, primary, src);
    ID3D12Device_CreateUnorderedAccessView(d, buffers ? image : decoy, NULL, buffers ? &r16 : NULL, second);
    ID3D12Device_CreateUnorderedAccessView(d, decoy, NULL, primary, other);
    ID3D12Device_CreateUnorderedAccessView(d, decoy, NULL, primary, dst);
    // Both heaps are full. A range copy must reclaim the old aliases and keep
    // the new ones independent even when allocation order differs between heaps.
    ID3D12Device_CopyDescriptorsSimple(d, 2, dst, src, hd.Type);
    ID3D12Device_CopyDescriptorsSimple(d, 1, dst, second, hd.Type);
    ID3D12Device_CopyDescriptorsSimple(d, 1, dst, src, hd.Type);
    ID3D12Device_CreateUnorderedAccessView(d, decoy, NULL, primary, src);
    ID3D12DescriptorHeap_Release(cpu);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, seed, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &gpu);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_Dispatch(l, buffers ? 1 : width, 1, 1);
    if (wide) {
        D3D12_RESOURCE_BARRIER order = {.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV, .UAV = {image}};
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &order);
        ID3D12GraphicsCommandList_SetPipelineState(l, wide);
        if (buffers) ID3D12GraphicsCommandList_Dispatch(l, 1, 1, 1);
        else ID3D12GraphicsCommandList_Dispatch(l, width, 1, 5);
    }
    D3D12_RESOURCE_BARRIER copy = {.Transition = {image, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &copy);
    if (buffers) {
        ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, image, 0, buffer.Width);
    } else {
        D3D12_TEXTURE_COPY_LOCATION source = {.pResource = image, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_TEXTURE_COPY_LOCATION dest = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        ID3D12Device_GetCopyableFootprints(d, &texture, 0, 1, 0, &dest.PlacedFootprint, NULL, NULL, NULL);
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &dest, 0, 0, 0, &source, NULL);
    }
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    void *mapped = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, &mapped) == S_OK);
    const uint32_t *words = mapped;
    for (unsigned x = 0; x < width; ++x) {
        if (buffers) {
            const unsigned i = x / 2;
            if (x & 1) {
                const uint16_t *half = (const uint16_t *)mapped + 128;
                EXPECT(half[i] == 100 + x && half[16 + i] == 32);
            } else {
                const uint32_t *view = words + 4;
                EXPECT(view[i] == 100 + x + (wide != NULL) && view[16 + i] == 48);
                if (wide) EXPECT(view[32 + i] == 48 * 4 + 100 + x);
            }
            continue;
        }
        if (bgra) {
            const unsigned char *pixel = (const unsigned char *)mapped + 4 * x;
            EXPECT(pixel[0] == 221 - x && pixel[1] == 74 && pixel[2] == 17 + x && pixel[3] == 143);
            continue;
        }
        // z=4 beats a high word of 3 despite the seed's larger low word. A high
        // word of 4 wins on the low word. A high word of 5 always wins.
        int replaced = wide && x % 3 == 0;
        EXPECT(words[2 * x] == (replaced ? x : (0x80000000u | x)));
        EXPECT(words[2 * x + 1] == (replaced ? 4u : 3u + x % 3));
    }
    ID3D12Resource_Unmap(readback, 0, NULL);
    if (buffers) printf("R16/R32 typed stores passed, raw atomic add %s\n", wide ? "passed" : "not requested");
    else if (bgra) puts("BGRA8 typed store and byte order passed");
    else printf("RG32_UINT readback passed, R64ui atomic maximum %s\n", wide ? "passed" : "unsupported");
    ID3D12Fence_Release(f);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    ID3D12DescriptorHeap_Release(gpu);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(decoy);
    ID3D12Resource_Release(image);
    if (wide) ID3D12PipelineState_Release(wide);
    ID3D12PipelineState_Release(seed);
    ID3D12RootSignature_Release(root);
    EXPECT(ID3D12Device_Release(d) == 0);
    return 0;
}
