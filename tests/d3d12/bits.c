// Shader model 5's bit instructions (ubfe, ibfe, bfi, countbits, firstbit_hi, firstbit_lo, firstbit_shi) with every width and offset
// up to 35, each taken modulo 32: fields of no bits, and fields that run past bit 31, which Vulkan's own instructions leave undefined.
// Four lanes at a time, each with a width and offset of its own. Argument: bits.cs.dxbc (bits_tokens.py).
// products.cs.dxil with --products instead checks both words of each signed and unsigned product.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <pthread.h>
#include <stdint.h>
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

enum { THREADS = 4096, IN = 12, OUT = 28 };       // words a thread reads and writes
static const char *names[] = {"ubfe", "ibfe", "bfi", "countbits", "firstbit_hi", "firstbit_lo", "firstbit_shi"};

static uint32_t highest(uint32_t v) {
    for (int k = 0; k < 32; ++k)
        if (v >> (31 - k) & 1) return (uint32_t)k;
    return ~0u;
}
// What Direct3D's rules give, a bit at a time.
static uint32_t expected(int operation, uint32_t width, uint32_t offset, uint32_t value, uint32_t base) {
    uint32_t r = 0;
    width &= 31;
    offset &= 31;
    switch (operation) {
    case 0: case 1:
        if (!width) return 0;
        for (uint32_t k = 0; k < 32; ++k) {
            uint32_t from = offset + (k < width ? k : width - 1);
            if (from > 31) from = 31;
            const int inside = k < width && offset + k < 32;
            if (inside || operation == 1) r |= (value >> from & 1) << k;
        }
        return r;
    case 2:
        for (uint32_t k = 0; k < 32; ++k) r |= ((k >= offset && k - offset < width ? value >> (k - offset) : base >> k) & 1) << k;
        return r;
    case 3:
        for (int k = 0; k < 32; ++k) r += value >> k & 1;
        return r;
    case 4: return highest(value);
    case 5:
        for (uint32_t k = 0; k < 32; ++k)
            if (value >> k & 1) return k;
        return ~0u;
    default: return highest(value >> 31 ? ~value : value);
    }
}

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 bytes, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = bytes, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = flags};
    ID3D12Resource *r = NULL;
    HRESULT made = ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r);
    return made == S_OK ? r : NULL;
}

// Share the device, root and code, but request independent COM objects. Hold all of them until every
// create returns. Dropping all but one before dispatch checks the lifetime of the shared native pipeline.
enum { CALLERS = 8 };
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate = PTHREAD_COND_INITIALIZER;
static unsigned ready;
static ID3D12Device *owner;
static D3D12_COMPUTE_PIPELINE_STATE_DESC shared;

struct request {
    HRESULT status;
    ID3D12PipelineState *pipeline;
};

static void *create(void *out) {
    struct request *request = out;
    pthread_mutex_lock(&mutex);
    if (++ready == CALLERS) pthread_cond_broadcast(&gate);
    while (ready < CALLERS) pthread_cond_wait(&gate, &mutex);
    pthread_mutex_unlock(&mutex);
    request->status = ID3D12Device_CreateComputePipelineState(owner, &shared, &IID_ID3D12PipelineState, (void **)&request->pipeline);
    return NULL;
}

int main(int argc, char **argv) {
    const int products = argc == 3 && !strcmp(argv[2], "--products");
    const int concurrent = argc == 3 && !strcmp(argv[2], "--concurrent");
    const int unsupported = argc == 4 && !strcmp(argv[2], "--unsupported");
    const int save = argc == 4 && !strcmp(argv[2], "--save");
    const int load = argc == 4 && !strcmp(argv[2], "--load");
    const int stale = argc == 4 && !strcmp(argv[2], "--stale");
    const int reject = stale || (argc == 4 && !strcmp(argv[2], "--reject"));
    EXPECT(argc == 2 || products || concurrent || unsupported || save || load || reject);
    static char code[1 << 13];
    FILE *file = fopen(argv[1], "rb");
    EXPECT(file);
    const size_t size = fread(code, 1, sizeof code, file);
    fclose(file);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_ROOT_PARAMETER parameters[2] = {{.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV}, {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV}};
    D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 2, .pParameters = parameters};
    if (unsupported) rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED;
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    EXPECT(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature,
                                            (void **)&root) == S_OK);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {.pRootSignature = root, .CS = {code, size}};
    ID3D12PipelineState *pipeline = NULL;
    if (load || reject) {
        FILE *saved = fopen(argv[3], "rb");
        EXPECT(saved && !fseek(saved, 0, SEEK_END));
        long length = ftell(saved);
        EXPECT(length > 0 && length <= 16 * 1024 * 1024 + 68 && !fseek(saved, 0, SEEK_SET));
        // The blob comes from a byte stream. Its address need not be word aligned.
        unsigned char *bytes = malloc((size_t)length + 1);
        EXPECT(bytes && fread(bytes + 1, 1, (size_t)length, saved) == (size_t)length);
        fclose(saved);
        pd.CachedPSO = (D3D12_CACHED_PIPELINE_STATE){bytes + 1, (size_t)length};
        HRESULT hr = ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline);
        free(bytes);
        if (reject) {
            EXPECT(FAILED(hr) && !pipeline);
            if (stale) EXPECT((uint32_t)hr == 0x887e0002u); // D3D12_ERROR_DRIVER_VERSION_MISMATCH
            ID3D12RootSignature_Release(root);
            ID3D10Blob_Release(blob);
            ID3D12Device_Release(d);
            return 0;
        }
        EXPECT(hr == S_OK && pipeline);
    } else if (concurrent || unsupported) {
        pthread_t workers[CALLERS];
        struct request requests[CALLERS] = {0};
        owner = d;
        shared = pd;
        // Race an unsupported shader, then create and execute the supported one
        // with the same device and root signature.
        char other[8192];
        if (unsupported) {
            file = fopen(argv[3], "rb");
            EXPECT(file);
            shared.CS = (D3D12_SHADER_BYTECODE){other, fread(other, 1, sizeof other, file)};
            EXPECT(shared.CS.BytecodeLength && feof(file));
            fclose(file);
        }
        for (int i = 0; i < CALLERS; ++i) EXPECT(!pthread_create(&workers[i], NULL, create, &requests[i]));
        for (int i = 0; i < CALLERS; ++i) {
            EXPECT(!pthread_join(workers[i], NULL));
            if (unsupported) {
                EXPECT(requests[i].status == DXGI_ERROR_UNSUPPORTED && !requests[i].pipeline);
                continue;
            }
            EXPECT(requests[i].status == S_OK && requests[i].pipeline);
            for (int j = 0; j < i; ++j) EXPECT(requests[i].pipeline != requests[j].pipeline);
        }
        EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
        if (!unsupported) {
            for (int i = 0; i < CALLERS; ++i) EXPECT(ID3D12PipelineState_Release(requests[i].pipeline) == 0);
        }
    } else {
        EXPECT(ID3D12Device_CreateComputePipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipeline) == S_OK);
    }
    if (save) {
        ID3DBlob *compiled = NULL;
        EXPECT(ID3D12PipelineState_GetCachedBlob(pipeline, &compiled) == S_OK && compiled);
        FILE *saved = fopen(argv[3], "wb");
        size_t bytes = ID3D10Blob_GetBufferSize(compiled);
        EXPECT(saved && fwrite(ID3D10Blob_GetBufferPointer(compiled), 1, bytes, saved) == bytes && !fclose(saved));
        ID3D10Blob_Release(compiled);
    }
    const UINT64 in_bytes = THREADS * IN * 4, out_bytes = THREADS * OUT * 4;
    ID3D12Resource *input = buffer(d, D3D12_HEAP_TYPE_UPLOAD, in_bytes, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *output = buffer(d, D3D12_HEAP_TYPE_DEFAULT, out_bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, out_bytes, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(input && output && readback);
    static uint32_t data[THREADS * IN];
    static const uint32_t edges[] = {0, ~0u, 1, 0x80000000, 0x7fffffff, 0xfffffffe, 0x00010000, 0xa5a5a5a5};
    uint32_t random = 12345;
    for (uint32_t t = 0; t < THREADS; ++t)
        for (uint32_t k = 0; k < 4; ++k) {
            const uint32_t n = 4 * t + k, round = n / (36 * 36);
            random = random * 1664525 + 1013904223;
            data[IN * t + k] = round < 2 || n % 3 ? random ^ random >> 16 : edges[(n / 3 + round) % 8];
            data[IN * t + 4 + k] = n % 36;
            data[IN * t + 8 + k] = n / 36 % 36;
        }
    void *mapped = NULL;
    EXPECT(ID3D12Resource_Map(input, 0, NULL, &mapped) == S_OK);
    memcpy(mapped, data, sizeof data);
    ID3D12Resource_Unmap(input, 0, NULL);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, pipeline, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    ID3D12GraphicsCommandList_SetComputeRootSignature(l, root);
    ID3D12GraphicsCommandList_SetComputeRootShaderResourceView(l, 0, ID3D12Resource_GetGPUVirtualAddress(input));
    ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 1, ID3D12Resource_GetGPUVirtualAddress(output));
    ID3D12GraphicsCommandList_Dispatch(l, THREADS / 64, 1, 1);
    D3D12_RESOURCE_BARRIER to = {.Transition = {output, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &to);
    ID3D12GraphicsCommandList_CopyBufferRegion(l, readback, 0, output, 0, out_bytes);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, &mapped) == S_OK);
    const uint32_t *results = mapped;
    int bad = 0;
    for (uint32_t t = 0; t < THREADS; ++t) {
        if (products) {
            const uint32_t x = data[IN * t], y = data[IN * t + 1];
            const uint64_t u = (uint64_t)x * y, s = (uint64_t)((int64_t)(int32_t)x * (int32_t)y);
            const uint32_t expected_words[] = {(uint32_t)(u >> 32), (uint32_t)u, (uint32_t)(s >> 32), (uint32_t)s};
            for (int k = 0; k < 4; ++k)
                if (results[4 * t + k] != expected_words[k] && bad++ < 8)
                    fprintf(stderr, "product %08x * %08x, word %d: got %08x, expected %08x\n",
                            x, y, k, results[4 * t + k], expected_words[k]);
            continue;
        }
        for (int o = 0; o < 7; ++o)
            for (uint32_t k = 0; k < 4; ++k) {
                const uint32_t *in = data + IN * t, width = in[4 + k], offset = in[8 + k], base = in[(k + 1) % 4];
                const uint32_t got = results[OUT * t + 4 * o + k], want = expected(o, width, offset, in[k], base);
                if (got != want && bad++ < 8)
                    fprintf(stderr, "%s width %u offset %u value %08x base %08x: %08x, not %08x\n", names[o], width, offset, in[k], base, got, want);
            }
    }
    EXPECT(!bad);
    ID3D12Resource_Unmap(readback, 0, NULL);
    ID3D12Fence_Release(f);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    ID3D12Resource_Release(readback);
    ID3D12Resource_Release(output);
    ID3D12Resource_Release(input);
    ID3D12PipelineState_Release(pipeline);
    ID3D12RootSignature_Release(root);
    ID3D10Blob_Release(blob);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("bits: %d results\n", THREADS * 28);
    return 0;
}
