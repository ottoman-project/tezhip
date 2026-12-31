// Ray tracing on an 8 x 8 launch (tests/d3d12/rays.hlsl), whose results a buffer takes:
// - A pipeline from a DXIL library and a collection, its shaders' identifiers and stack sizes; what is refused.
// - Bottom-level structures of indexed, of transformed and of non-opaque triangles and of a box; a top-level one over them, named
//   through a descriptor and through a root descriptor.
// - Shader records with local root constants, a root descriptor and a descriptor table; miss, hit, any-hit, intersection and callable
//   shaders; a trace from a closest hit shader.
// - Compacted and cloned structures, their sizes, a top-level structure updated in place and rebuilt over, and one serialized.
// Where the tier is 0, state objects are refused.
// - Inline queries in a compute program where supported. Tier 1.1: launches predicated and indirect (counted, two a call), a pipeline added to, and one
//   whose configuration skips procedural primitives.
// Arguments: rays.lib.dxil, rays.root.bin, rays.local.bin, rays.cs.dxil (tests/d3d12/rays.py).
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

enum { N = 8, RECORD = 64, AS_BYTES = 1 << 20 };

static WCHAR *w(const char *s) {
    static WCHAR names[512][64];
    static int next;
    WCHAR *out = names[next++ % 512];
    int k = 0;
    for (; s[k]; ++k) out[k] = (WCHAR)s[k];
    out[k] = 0;
    return out;
}

static void *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *data = malloc(*size);
    if (data && fread(data, 1, *size, f) != *size) { free(data); data = NULL; }
    fclose(f);
    return data;
}

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 width, D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = width, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = flags};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

static struct {
    ID3D12Device5 *d;
    ID3D12CommandQueue *queue;
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList4 *list;
    ID3D12Fence *fence;
    UINT64 value;
    ID3D12DescriptorHeap *heap;
    ID3D12RootSignature *root;
    ID3D12StateObject *object;
    ID3D12Resource *upload, *structures, *scratch, *result, *readback, *table;
    uint8_t *mapped, *read;
    UINT64 scratch_used;
} g;

static int submit(void) {
    EXPECT(ID3D12GraphicsCommandList4_Close(g.list) == S_OK);
    ID3D12CommandList *lists[1] = {(ID3D12CommandList *)g.list};
    ID3D12CommandQueue_ExecuteCommandLists(g.queue, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(g.queue, g.fence, ++g.value) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(g.fence, g.value, NULL) == S_OK);
    EXPECT(ID3D12Device5_GetDeviceRemovedReason(g.d) == S_OK);
    EXPECT(ID3D12CommandAllocator_Reset(g.allocator) == S_OK);
    EXPECT(ID3D12GraphicsCommandList4_Reset(g.list, g.allocator, NULL) == S_OK);
    g.scratch_used = 0;
    return 0;
}

static void uav_barrier(void) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV};
    ID3D12GraphicsCommandList4_ResourceBarrier(g.list, 1, &b);
}

// Builds at `to` (in g.structures), updating from there with `update`; its sizes checked against `room`.
static int build(D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS *in, UINT64 to, UINT64 room, int update,
                 const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC *info, UINT count) {
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes = {0};
    ID3D12Device5_GetRaytracingAccelerationStructurePrebuildInfo(g.d, in, &sizes);
    EXPECT(sizes.ResultDataMaxSizeInBytes && sizes.ResultDataMaxSizeInBytes <= room && sizes.ScratchDataSizeInBytes);
    UINT64 base = ID3D12Resource_GetGPUVirtualAddress(g.structures);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc = {.DestAccelerationStructureData = base + to, .Inputs = *in,
        .ScratchAccelerationStructureData = ID3D12Resource_GetGPUVirtualAddress(g.scratch) + g.scratch_used};
    if (update) {
        desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
        desc.SourceAccelerationStructureData = base + to;
        EXPECT(sizes.UpdateScratchDataSizeInBytes);
    }
    g.scratch_used += (sizes.ScratchDataSizeInBytes + sizes.UpdateScratchDataSizeInBytes + 255) & ~255ull;
    EXPECT(g.scratch_used <= AS_BYTES);
    ID3D12GraphicsCommandList4_BuildRaytracingAccelerationStructure(g.list, &desc, count, info);
    return 0;
}

static D3D12_DISPATCH_RAYS_DESC launch_desc(UINT64 records) {
    return (D3D12_DISPATCH_RAYS_DESC){.RayGenerationShaderRecord = {records, RECORD}, .MissShaderTable = {records + 64, 2 * RECORD, RECORD},
        .CallableShaderTable = {records + 192, 2 * RECORD, RECORD}, .HitGroupTable = {records + 320, 3 * RECORD, RECORD}, .Width = N, .Height = N, .Depth = 1};
}

// The result buffer's first `bytes` to g.read, and the list executed.
static int read_back(UINT64 bytes) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION, .Transition = {g.result, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList4_ResourceBarrier(g.list, 1, &b);
    ID3D12GraphicsCommandList4_CopyBufferRegion(g.list, g.readback, 0, g.result, 0, bytes);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    ID3D12GraphicsCommandList4_ResourceBarrier(g.list, 1, &b);
    return submit();
}

static void bind(UINT64 by_root);

// One launch, the structure through a root descriptor with `by_root` (its address) and else through the heap's; the results in g.read.
static int launch(UINT64 by_root, UINT64 records) {
    bind(by_root);
    D3D12_DISPATCH_RAYS_DESC rays = launch_desc(records);
    ID3D12GraphicsCommandList4_DispatchRays(g.list, &rays);
    return read_back(16 * N * N);
}

static void bind(UINT64 by_root) {
    ID3D12DescriptorHeap *heaps[1] = {g.heap};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu;
    gpu = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(g.heap);
    ID3D12GraphicsCommandList4_SetDescriptorHeaps(g.list, 1, heaps);
    ID3D12GraphicsCommandList4_SetComputeRootSignature(g.list, g.root);
    ID3D12GraphicsCommandList4_SetPipelineState1(g.list, g.object);
    ID3D12GraphicsCommandList4_SetComputeRoot32BitConstant(g.list, 0, by_root != 0, 0);
    ID3D12GraphicsCommandList4_SetComputeRoot32BitConstant(g.list, 0, 0, 1);
    ID3D12GraphicsCommandList4_SetComputeRootUnorderedAccessView(g.list, 1, ID3D12Resource_GetGPUVirtualAddress(g.result));
    ID3D12GraphicsCommandList4_SetComputeRootShaderResourceView(g.list, 2, by_root);
    ID3D12GraphicsCommandList4_SetComputeRootDescriptorTable(g.list, 3, gpu);
}

// The expected results: quadrant (x / 4, y / 4) holds what `kind` says: 0 nothing, 1 triangles, 2 the circle, 3 triangles with odd
// columns ignored; instance ids 5, 6 and 7 and indices 0, 1 and 2 as they are placed; `quadrant` names each one's.
static int check(const int quadrant[4], int line) {
    const uint32_t *r = (const uint32_t *)g.read;
    for (uint32_t y = 0; y < N; ++y)
        for (uint32_t x = 0; x < N; ++x) {
            int kind = quadrant[y / 4 * 2 + x / 4];
            uint32_t lx = x % 4, ly = y % 4, want[4] = {1, 201, 203, 0};
            double cx = lx + 0.5 - 2, cy = ly + 0.5 - 2;
            if (kind == 1 || (kind == 3 && !(x & 1))) {
                // Primitive 0 is the triangle below the diagonal from (4, 0) to (0, 4); centres on it may be either's.
                uint32_t id = kind == 1 ? 5 : 7, first = 100 + 10 * id + 1000000 * (kind == 1 ? 0 : 2) + 1000 + 211;
                uint32_t got = r[4 * (y * N + x)];
                want[0] = lx + ly < 3 ? first : lx + ly > 3 ? first + 1 : (got == first || got == first + 1) ? got : first;
                want[1] = (kind == 1 ? 301 : 321) + 10000;
                want[2] = 700000 + 41 + 100 * (kind == 1 ? 51 : 61);
                want[3] = (kind == 1 ? 100 : 200) * 100;
            } else if (kind == 2 && cx * cx + cy * cy < 2) {
                want[0] = 100 + 60 + 7;
                want[1] = 311;
                want[2] = (10 * lx + 5) + 100 * (10 * ly + 5);
                want[3] = 150 * 100;
            }
            want[3] += 2 * x + 222;
            if (memcmp(want, r + 4 * (y * N + x), 16)) {
                fprintf(stderr, "line %d: (%u, %u): %u %u %u %u, not %u %u %u %u\n", line, x, y, r[4 * (y * N + x)], r[4 * (y * N + x) + 1],
                        r[4 * (y * N + x) + 2], r[4 * (y * N + x) + 3], want[0], want[1], want[2], want[3]);
                return 1;
            }
        }
    return 0;
}

// A Vulkan device can run queries even when some other tier 1.1 operations are missing.
static int queries(const int first[4], const void *cs, size_t cs_size, UINT64 top, int required) {
    ID3D12Device *d = (ID3D12Device *)g.d;
    // Inline queries, the structure from the heap and from a root descriptor.
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {.pRootSignature = g.root, .CS = {cs, cs_size}};
    ID3D12PipelineState *inlined = NULL;
    HRESULT status = ID3D12Device_CreateComputePipelineState(d, &cd, &IID_ID3D12PipelineState, (void **)&inlined);
    if (!required && status == DXGI_ERROR_UNSUPPORTED) {
        EXPECT(!inlined);
        return 0;
    }
    EXPECT(status == S_OK && inlined);
    for (int by_root = 0; by_root < 2; ++by_root) {
        bind(by_root ? top : 0);
        ID3D12GraphicsCommandList4_SetPipelineState(g.list, inlined);
        ID3D12GraphicsCommandList4_Dispatch(g.list, 1, 1, 1);
        memset(g.read, 0xcd, 4096);
        if (read_back(16 * N * N)) return 1;
        const uint32_t *r = (const uint32_t *)g.read;
        for (uint32_t y = 0; y < N; ++y)
            for (uint32_t x = 0; x < N; ++x, r += 4) {
                int kind = first[y / 4 * 2 + x / 4];
                uint32_t lx = x % 4, ly = y % 4, want[4] = {0, 0, 0, 0};
                double cx = lx + 0.5 - 2, cy = ly + 0.5 - 2;
                if (kind == 1 || (kind == 3 && !(x & 1))) {
                    uint32_t second = lx + ly > 3 || (lx + ly == 3 && r[0] % 10 == 1);
                    want[0] = kind == 1 ? 150 : 170 + 2000 + 20000;
                    want[0] += second;
                    want[1] = kind == 1 ? 100 : 200;
                    want[2] = (kind == 1 ? 0 : 400) + 10000;
                    // (0,0), (0,4), (4,0): the sum is (x + y) / 4. (4,0), (0,4), (4,4): 1 less y's part, (x - 4 ... ): (4 - x) / 4 + the rest.
                    want[3] = second ? 2 * lx + 2 * ly + 2 - 8 + 2 * (4 - lx) - 1 : 2 * (lx + ly + 1);
                } else if (kind == 2 && cx * cx + cy * cy < 2) {
                    want[0] = 200 + 60 + 1000 + 10000;
                    want[1] = 150;
                    want[2] = 40;
                    want[3] = 99;
                }
                if (memcmp(want, r, 16)) {
                    fprintf(stderr, "inline (%u, %u): %u %u %u %u, not %u %u %u %u\n", x, y, r[0], r[1], r[2], r[3], want[0], want[1], want[2], want[3]);
                    return 1;
                }
            }
    }
    ID3D12PipelineState_Release(inlined);
    printf("inline queries: 64 rays by heap and by root\n");
    return 0;
}

// Tier 1.1 over the scene `first` describes. The shader records at `records` hold the identifiers of the pipeline made from `desc`.
static int newer(const int first[4], D3D12_STATE_OBJECT_DESC *desc, UINT64 up, UINT64 records, const void *lib,
                 size_t lib_size, D3D12_LOCAL_ROOT_SIGNATURE *locals) {
    ID3D12Device *d = (ID3D12Device *)g.d;
    // Two indirect launches a call, the second past the count, which is 1; the first of a narrower launch would show in the results.
    D3D12_INDIRECT_ARGUMENT_DESC argument = {.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_RAYS};
    D3D12_COMMAND_SIGNATURE_DESC sd = {.ByteStride = sizeof(D3D12_DISPATCH_RAYS_DESC) + 8, .NumArgumentDescs = 1, .pArgumentDescs = &argument};
    ID3D12CommandSignature *signature = NULL;
    EXPECT(ID3D12Device_CreateCommandSignature(d, &sd, NULL, &IID_ID3D12CommandSignature, (void **)&signature) == S_OK);
    D3D12_DISPATCH_RAYS_DESC rays = launch_desc(records), other = rays;
    other.MissShaderTable.StartAddress += 64;    // `clear` in place of `sky`, for launches that are not to be
    memcpy(g.mapped + 8192, &rays, sizeof rays);
    memcpy(g.mapped + 8192 + sd.ByteStride, &other, sizeof other);
    const uint32_t counted = 1;
    memcpy(g.mapped + 8192 + 512, &counted, 4);
    const uint64_t predicates[2] = {0, 1};
    memcpy(g.mapped + 8192 + 520, predicates, 16);
    for (int with_count = 0; with_count < 2; ++with_count) {
        bind(0);
        memset(g.read, 0xcd, 4096);
        if (with_count) ID3D12GraphicsCommandList4_ExecuteIndirect(g.list, signature, 2, g.upload, 8192, g.upload, 8192 + 512);
        else ID3D12GraphicsCommandList4_ExecuteIndirect(g.list, signature, 1, g.upload, 8192, NULL, 0);
        if (read_back(16 * N * N) || check(first, __LINE__)) return 1;
    }
    ID3D12CommandSignature_Release(signature);

    // Predicated: the launch drawn, then one that is not over it.
    bind(0);
    memset(g.read, 0xcd, 4096);
    ID3D12GraphicsCommandList4_SetPredication(g.list, g.upload, 8192 + 528, D3D12_PREDICATION_OP_EQUAL_ZERO);
    ID3D12GraphicsCommandList4_DispatchRays(g.list, &rays);
    uav_barrier();
    ID3D12GraphicsCommandList4_SetPredication(g.list, g.upload, 8192 + 520, D3D12_PREDICATION_OP_EQUAL_ZERO);
    ID3D12GraphicsCommandList4_DispatchRays(g.list, &other);
    ID3D12GraphicsCommandList4_SetPredication(g.list, NULL, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
    if (read_back(16 * N * N) || check(first, __LINE__)) return 1;

    // Added to: a second library's miss shader and hit group, the parent's identifiers still good, the circle's now the new group's.
    ID3D12Device7 *d7 = NULL;
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device7, (void **)&d7) == S_OK);
    ID3D12StateObject *parent = g.object, *plain = NULL, *more = NULL;
    D3D12_STATE_SUBOBJECT all[16];
    memcpy(all, desc->pSubobjects, desc->NumSubobjects * sizeof all[0]);
    D3D12_STATE_OBJECT_DESC growing = {desc->Type, desc->NumSubobjects + 1, all};
    D3D12_STATE_OBJECT_CONFIG config = {D3D12_STATE_OBJECT_FLAG_ALLOW_STATE_OBJECT_ADDITIONS};
    all[desc->NumSubobjects] = (D3D12_STATE_SUBOBJECT){D3D12_STATE_SUBOBJECT_TYPE_STATE_OBJECT_CONFIG, &config};
    D3D12_EXPORT_DESC added_exports[1] = {{w("new_triangles"), w("triangles"), 0}};
    D3D12_DXIL_LIBRARY_DESC added_library = {{lib, lib_size}, 1, added_exports};
    D3D12_HIT_GROUP_DESC added_group = {w("new_solid"), D3D12_HIT_GROUP_TYPE_TRIANGLES, NULL, w("new_triangles"), NULL};
    D3D12_STATE_SUBOBJECT additions[3] = {{D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &added_library}, {D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &added_group},
        {D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE, locals}};
    D3D12_STATE_OBJECT_DESC addition = {D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE, 3, additions};
    EXPECT(ID3D12Device7_AddToStateObject(d7, &addition, parent, &IID_ID3D12StateObject, (void **)&more) == E_INVALIDARG && !more);
    // The associations point into the description's own array.
    D3D12_SUBOBJECT_TO_EXPORTS_ASSOCIATION moved = *(const D3D12_SUBOBJECT_TO_EXPORTS_ASSOCIATION *)all[8].pDesc;
    moved.pSubobjectToAssociate = &all[0];
    all[8].pDesc = &moved;
    EXPECT(ID3D12Device5_CreateStateObject(g.d, &growing, &IID_ID3D12StateObject, (void **)&plain) == S_OK);
    EXPECT(ID3D12Device7_AddToStateObject(d7, &addition, plain, &IID_ID3D12StateObject, (void **)&more) == S_OK);
    ID3D12Device7_Release(d7);
    ID3D12StateObjectProperties *before = NULL, *after = NULL;
    EXPECT(ID3D12StateObject_QueryInterface(plain, &IID_ID3D12StateObjectProperties, (void **)&before) == S_OK);
    EXPECT(ID3D12StateObject_QueryInterface(more, &IID_ID3D12StateObjectProperties, (void **)&after) == S_OK);
    const char *names[8] = {"gen", "sky", "clear", "unused_call", "doubled", "solid", "box_group", "holed"};
    uint8_t *own = g.mapped + 12288;
    memcpy(own, g.mapped + 4096, 512);
    for (int k = 0; k < 8; ++k) {
        const void *a = ID3D12StateObjectProperties_GetShaderIdentifier(before, w(names[k])), *b = ID3D12StateObjectProperties_GetShaderIdentifier(after, w(names[k]));
        EXPECT(a && b && !memcmp(a, b, 32));
        memcpy(own + 64 * k, a, 32);
    }
    const void *fresh = ID3D12StateObjectProperties_GetShaderIdentifier(after, w("new_solid"));
    EXPECT(fresh && !ID3D12StateObjectProperties_GetShaderIdentifier(before, w("new_solid")));
    memcpy(own + 64 * 5, fresh, 32);
    ID3D12StateObjectProperties_Release(before);
    ID3D12StateObjectProperties_Release(after);
    EXPECT(ID3D12StateObject_Release(plain) == 0);
    g.object = more;
    memset(g.read, 0xcd, 4096);
    if (launch(0, up + 12288) || check(first, __LINE__)) return 1;
    EXPECT(ID3D12StateObject_Release(more) == 0);

    // A pipeline skipping procedural primitives.
    D3D12_RAYTRACING_PIPELINE_CONFIG1 skipping = {2, D3D12_RAYTRACING_PIPELINE_FLAG_SKIP_PROCEDURAL_PRIMITIVES};
    all[6] = (D3D12_STATE_SUBOBJECT){D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG1, &skipping};
    EXPECT(ID3D12Device5_CreateStateObject(g.d, &growing, &IID_ID3D12StateObject, (void **)&g.object) == S_OK);
    EXPECT(ID3D12StateObject_QueryInterface(g.object, &IID_ID3D12StateObjectProperties, (void **)&after) == S_OK);
    for (int k = 0; k < 8; ++k) memcpy(own + 64 * k, ID3D12StateObjectProperties_GetShaderIdentifier(after, w(names[k])), 32);
    ID3D12StateObjectProperties_Release(after);
    const int skipped[4] = {first[0], 0, first[2], first[3]};
    memset(g.read, 0xcd, 4096);
    if (launch(0, up + 12288) || check(skipped, __LINE__)) return 1;
    EXPECT(ID3D12StateObject_Release(g.object) == 0);
    g.object = parent;
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 5 && argc != 7) return 2;
    size_t lib_size = 0, root_size = 0, local_size = 0;
    void *lib = read_file(argv[1], &lib_size), *root_bytes = read_file(argv[2], &root_size), *local_bytes = read_file(argv[3], &local_size);
    EXPECT(lib && root_bytes && local_bytes);
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device5, (void **)&g.d) == S_OK);
    ID3D12Device *d = (ID3D12Device *)g.d;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options = {0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof options) == S_OK);
    ID3D12RootSignature *local = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, root_bytes, root_size, &IID_ID3D12RootSignature, (void **)&g.root) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, local_bytes, local_size, &IID_ID3D12RootSignature, (void **)&local) == S_OK);

    // The procedural hit group and its shaders come from a collection, the rest from the library.
    D3D12_EXPORT_DESC boxed[2] = {{w("circle"), NULL, 0}, {w("round_hit"), w("circled"), 0}};
    D3D12_DXIL_LIBRARY_DESC boxed_library = {{lib, lib_size}, 2, boxed};
    D3D12_HIT_GROUP_DESC box_group = {w("box_group"), D3D12_HIT_GROUP_TYPE_PROCEDURAL_PRIMITIVE, NULL, w("round_hit"), w("circle")};
    D3D12_RAYTRACING_SHADER_CONFIG shader_config = {20, 8};
    D3D12_RAYTRACING_PIPELINE_CONFIG pipeline_config = {2};
    D3D12_GLOBAL_ROOT_SIGNATURE global = {g.root};
    D3D12_LOCAL_ROOT_SIGNATURE locals = {local};
    D3D12_STATE_SUBOBJECT collected[6] = {{D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &boxed_library}, {D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &box_group},
        {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG, &shader_config}, {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG, &pipeline_config},
        {D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE, &global}, {D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE, &locals}};
    D3D12_STATE_OBJECT_DESC collection_desc = {D3D12_STATE_OBJECT_TYPE_COLLECTION, 6, collected};
    ID3D12StateObject *collection = NULL;
    HRESULT made = ID3D12Device5_CreateStateObject(g.d, &collection_desc, &IID_ID3D12StateObject, (void **)&collection);
    if (options.RaytracingTier == D3D12_RAYTRACING_TIER_NOT_SUPPORTED) {
        EXPECT(!getenv("TEZHIP_EXPECT_RAY_QUERIES"));
        EXPECT(made == DXGI_ERROR_UNSUPPORTED && !collection);
        ID3D12RootSignature_Release(g.root);
        ID3D12RootSignature_Release(local);
        EXPECT(ID3D12Device5_Release(g.d) == 0);
        printf("rays: not supported\n");
        return 0;
    }
    EXPECT(made == S_OK);
    D3D12_EXPORT_DESC exports[8] = {{w("gen"), NULL, 0}, {w("sky"), NULL, 0}, {w("clear"), NULL, 0}, {w("triangles"), NULL, 0}, {w("odd"), NULL, 0},
        {w("unused_call"), NULL, 0}, {w("doubled"), NULL, 0}, {w("again"), w("\1?sky@@YAXUPayload@@@Z"), 0}};
    D3D12_DXIL_LIBRARY_DESC library = {{lib, lib_size}, 7, exports};
    D3D12_HIT_GROUP_DESC solid = {w("solid"), D3D12_HIT_GROUP_TYPE_TRIANGLES, NULL, w("triangles"), NULL};
    D3D12_HIT_GROUP_DESC holed = {w("holed"), D3D12_HIT_GROUP_TYPE_TRIANGLES, w("odd"), w("triangles"), NULL};
    D3D12_EXISTING_COLLECTION_DESC existing = {collection, 0, NULL};
    D3D12_STATE_SUBOBJECT parts[9] = {{D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE, &locals}, {D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &solid},
        {D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &holed}, {D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &library}, {D3D12_STATE_SUBOBJECT_TYPE_EXISTING_COLLECTION, &existing},
        {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG, &shader_config}, {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG, &pipeline_config},
        {D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE, &global}};
    // Every shader but the ray generation one takes the local root signature, by name.
    LPCWSTR takers[7] = {w("sky"), w("clear"), w("solid"), w("holed"), w("unused_call"), w("doubled"), w("box_group")};
    D3D12_SUBOBJECT_TO_EXPORTS_ASSOCIATION association = {&parts[0], 7, takers};
    parts[8] = (D3D12_STATE_SUBOBJECT){D3D12_STATE_SUBOBJECT_TYPE_SUBOBJECT_TO_EXPORTS_ASSOCIATION, &association};
    D3D12_STATE_OBJECT_DESC desc = {D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE, 9, parts};
    EXPECT(ID3D12Device5_CreateStateObject(g.d, &desc, &IID_ID3D12StateObject, (void **)&g.object) == S_OK);
    ID3D12StateObject *refused = NULL;
    // An export the library lacks, a hit group's shader of another kind, one that is not there, and an association with no export.
    exports[6].Name = w("missing");
    EXPECT(ID3D12Device5_CreateStateObject(g.d, &desc, &IID_ID3D12StateObject, (void **)&refused) == E_INVALIDARG && !refused);
    exports[6].Name = w("doubled");
    solid.ClosestHitShaderImport = w("sky");
    EXPECT(ID3D12Device5_CreateStateObject(g.d, &desc, &IID_ID3D12StateObject, (void **)&refused) == E_INVALIDARG && !refused);
    solid.ClosestHitShaderImport = w("nothing");
    EXPECT(ID3D12Device5_CreateStateObject(g.d, &desc, &IID_ID3D12StateObject, (void **)&refused) == E_INVALIDARG && !refused);
    solid.ClosestHitShaderImport = w("triangles");
    takers[0] = w("nothing");
    EXPECT(ID3D12Device5_CreateStateObject(g.d, &desc, &IID_ID3D12StateObject, (void **)&refused) == E_INVALIDARG && !refused);

    takers[0] = w("sky");

    // The same from a library that declares it all, by itself (1); or from parts of it, listed: its own association is left out, one of
    // a declared root signature by name takes its place, and a renamed shader is its hit groups' and the association's still (2).
    if (argc == 7) {
        size_t declared_size = 0;
        void *declared_bytes = read_file(argv[5], &declared_size);
        const int listed = atoi(argv[6]) == 2;
        EXPECT(declared_bytes && ID3D12StateObject_Release(g.object) == 0);
        D3D12_EXPORT_DESC some[16] = {{w("gen"), NULL, 0}, {w("sky"), NULL, 0}, {w("clear"), NULL, 0}, {w("closest"), w("triangles"), 0}, {w("odd"), NULL, 0},
            {w("unused_call"), NULL, 0}, {w("doubled"), NULL, 0}, {w("circle"), NULL, 0}, {w("circled"), NULL, 0}, {w("every"), NULL, 0}, {w("mine"), w("record"), 0},
            {w("solid"), NULL, 0}, {w("holed"), NULL, 0}, {w("box_group"), NULL, 0}, {w("levels"), NULL, 0}, {w("sizes"), NULL, 0}};
        D3D12_DXIL_LIBRARY_DESC declared = {{declared_bytes, declared_size}, listed ? 16 : 0, listed ? some : NULL};
        D3D12_DXIL_SUBOBJECT_TO_EXPORTS_ASSOCIATION by_name = {w("mine"), 7, takers};
        D3D12_STATE_SUBOBJECT whole[2] = {{D3D12_STATE_SUBOBJECT_TYPE_DXIL_SUBOBJECT_TO_EXPORTS_ASSOCIATION, &by_name}, {D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &declared}};
        D3D12_STATE_OBJECT_DESC declared_desc = {D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE, listed ? 2 : 1, listed ? whole : whole + 1};
        EXPECT(ID3D12Device5_CreateStateObject(g.d, &declared_desc, &IID_ID3D12StateObject, (void **)&g.object) == S_OK);
        if (listed) {
            // A subobject the library has not, and an association of one that is not exported by that name.
            some[15].Name = w("lengths");
            EXPECT(ID3D12Device5_CreateStateObject(g.d, &declared_desc, &IID_ID3D12StateObject, (void **)&refused) == E_INVALIDARG && !refused);
            some[15].Name = w("sizes");
            by_name.SubobjectToAssociate = w("record");
            EXPECT(ID3D12Device5_CreateStateObject(g.d, &declared_desc, &IID_ID3D12StateObject, (void **)&refused) == E_INVALIDARG && !refused);
        }
        free(declared_bytes);
    }

    ID3D12StateObjectProperties *properties = NULL;
    EXPECT(ID3D12StateObject_QueryInterface(g.object, &IID_ID3D12StateObjectProperties, (void **)&properties) == S_OK);
    ID3D12StateObject *same = NULL;
    EXPECT(ID3D12StateObjectProperties_QueryInterface(properties, &IID_ID3D12StateObject, (void **)&same) == S_OK && same == g.object);
    ID3D12StateObject_Release(same);
    const char *record_names[8] = {"gen", "sky", "clear", "unused_call", "doubled", "solid", "box_group", "holed"};
    const void *identifiers[8];
    for (int k = 0; k < 8; ++k) {
        identifiers[k] = ID3D12StateObjectProperties_GetShaderIdentifier(properties, w(record_names[k]));
        EXPECT(identifiers[k]);
        for (int j = 0; j < k; ++j) EXPECT(memcmp(identifiers[k], identifiers[j], D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES));
    }
    EXPECT(!ID3D12StateObjectProperties_GetShaderIdentifier(properties, w("nothing")));
    EXPECT(ID3D12StateObjectProperties_GetShaderStackSize(properties, w("gen")) < 0xffffffffu);
    EXPECT(ID3D12StateObjectProperties_GetShaderStackSize(properties, w("holed::anyhit")) < 0xffffffffu);
    EXPECT(ID3D12StateObjectProperties_GetShaderStackSize(properties, w("holed")) == 0xffffffffu);
    EXPECT(ID3D12StateObjectProperties_GetShaderStackSize(properties, w("nothing")) == 0xffffffffu);
    UINT64 stack = ID3D12StateObjectProperties_GetPipelineStackSize(properties);
    ID3D12StateObjectProperties_SetPipelineStackSize(properties, stack + 64);
    EXPECT(ID3D12StateObjectProperties_GetPipelineStackSize(properties) == stack + 64);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&g.queue) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&g.allocator) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator, NULL, &IID_ID3D12GraphicsCommandList4, (void **)&g.list) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&g.fence) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, .NumDescriptors = 16, .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&g.heap) == S_OK);
    g.upload = buffer(d, D3D12_HEAP_TYPE_UPLOAD, 65536, D3D12_RESOURCE_STATE_GENERIC_READ, 0);
    g.structures = buffer(d, D3D12_HEAP_TYPE_DEFAULT, AS_BYTES, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    g.scratch = buffer(d, D3D12_HEAP_TYPE_DEFAULT, AS_BYTES, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    g.result = buffer(d, D3D12_HEAP_TYPE_DEFAULT, 65536, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    g.readback = buffer(d, D3D12_HEAP_TYPE_READBACK, 65536, D3D12_RESOURCE_STATE_COPY_DEST, 0);
    EXPECT(g.upload && g.structures && g.scratch && g.result && g.readback);
    EXPECT(ID3D12Resource_Map(g.upload, 0, NULL, (void **)&g.mapped) == S_OK && ID3D12Resource_Map(g.readback, 0, NULL, (void **)&g.read) == S_OK);
    UINT64 up = ID3D12Resource_GetGPUVirtualAddress(g.upload), at = ID3D12Resource_GetGPUVirtualAddress(g.structures);

    // Upload layout: 0 vertices, 256 indices, 320 the transform, 384 the box, 512 instances, 1024 local buffers, 1280 texels, 4096 records.
    // The quad's triangles face the rays (clockwise seen from below them, Direct3D's front).
    const float quad[12] = {0, 0, 0, 0, 4, 0, 4, 0, 0, 4, 4, 0};
    const uint16_t indices[6] = {0, 1, 2, 2, 1, 3};
    const float half[12] = {0.5f, 0, 0, 0, 0, 0.5f, 0, 0, 0, 0, 1, 1};
    const float wide_quad[12] = {0, 0, 0, 0, 8, 0, 8, 0, 0, 8, 8, 0};
    const float box[6] = {0, 0, 0, 4, 4, 1};
    memcpy(g.mapped, quad, sizeof quad);
    memcpy(g.mapped + 64, wide_quad, sizeof wide_quad);
    memcpy(g.mapped + 256, indices, sizeof indices);
    memcpy(g.mapped + 320, half, sizeof half);
    memcpy(g.mapped + 384, box, sizeof box);
    const uint32_t words[8] = {40, 41, 0, 0, 50, 51, 60, 61};
    memcpy(g.mapped + 1024, words, sizeof words);

    // A 2 x 1 texture, red and green.
    D3D12_HEAP_PROPERTIES default_heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 2, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
        .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}};
    EXPECT(ID3D12Device_CreateCommittedResource(d, &default_heap, 0, &td, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&g.table) == S_OK);
    const uint32_t texels[2] = {0xff0000ff, 0xff00ff00};
    memcpy(g.mapped + 1280, texels, sizeof texels);
    D3D12_TEXTURE_COPY_LOCATION to = {g.table, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = 0}};
    D3D12_TEXTURE_COPY_LOCATION from = {g.upload, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {.PlacedFootprint = {1024 + 512, {DXGI_FORMAT_R8G8B8A8_UNORM, 2, 1, 1, 256}}}};
    memcpy(g.mapped + 1024 + 512, texels, sizeof texels);
    ID3D12GraphicsCommandList4_CopyTextureRegion(g.list, &to, 0, 0, 0, &from, NULL);
    D3D12_RESOURCE_BARRIER ready = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION, .Transition = {g.table, 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE}};
    ID3D12GraphicsCommandList4_ResourceBarrier(g.list, 1, &ready);

    // Bottom levels at 0, 64 KiB and 128 KiB; the top level at 256 KiB.
    enum { SOLID = 0, BOX = 0x10000, HOLED = 0x20000, TOP = 0x40000, COMPACT = 0x60000, CLONE = 0x70000, AGAIN = 0x80000, LAST = 0xf0000, ROOM = 0x10000 };
    D3D12_RAYTRACING_GEOMETRY_DESC solid_geometry = {D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES, D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE, {.Triangles = {0, DXGI_FORMAT_R16_UINT,
        DXGI_FORMAT_R32G32B32_FLOAT, 6, 4, up + 256, {up, 12}}}};
    D3D12_RAYTRACING_GEOMETRY_DESC box_geometry = {D3D12_RAYTRACING_GEOMETRY_TYPE_PROCEDURAL_PRIMITIVE_AABBS, 0, {.AABBs = {1, {up + 384, 24}}}};
    // Twice as wide, halved and moved one along z by its transform; pointed to.
    D3D12_RAYTRACING_GEOMETRY_DESC holed_geometry = {D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES, 0, {.Triangles = {up + 320, DXGI_FORMAT_R16_UINT,
        DXGI_FORMAT_R32G32B32_FLOAT, 6, 4, up + 256, {up + 64, 12}}}};
    const D3D12_RAYTRACING_GEOMETRY_DESC *holed_list[1] = {&holed_geometry};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS bottom = {D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL,
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION, 1, D3D12_ELEMENTS_LAYOUT_ARRAY, {.pGeometryDescs = &solid_geometry}};
    UINT64 info_at = ID3D12Resource_GetGPUVirtualAddress(g.result) + 4096;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC infos[2] = {{info_at, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE},
        {info_at + 8, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_CURRENT_SIZE}};
    if (build(&bottom, SOLID, ROOM, 0, infos, 2)) return 1;
    bottom.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    bottom.pGeometryDescs = &box_geometry;
    if (build(&bottom, BOX, ROOM, 0, NULL, 0)) return 1;
    bottom.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY_OF_POINTERS;
    bottom.ppGeometryDescs = holed_list;
    if (build(&bottom, HOLED, ROOM, 0, NULL, 0)) return 1;
    uav_barrier();
    D3D12_RAYTRACING_INSTANCE_DESC *instances = (D3D12_RAYTRACING_INSTANCE_DESC *)(g.mapped + 512);
    const float places[3][2] = {{0, 0}, {4, 0}, {0, 4}};
    for (UINT k = 0; k < 3; ++k) {
        instances[k] = (D3D12_RAYTRACING_INSTANCE_DESC){.InstanceID = 5 + k, .InstanceMask = 0xff, .InstanceContributionToHitGroupIndex = k,
            .AccelerationStructure = at + (k == 0 ? SOLID : k == 1 ? BOX : HOLED)};
        for (int i = 0; i < 3; ++i) instances[k].Transform[i][i] = 1;
        instances[k].Transform[0][3] = places[k][0];
        instances[k].Transform[1][3] = places[k][1];
    }
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS top = {D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL,
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE, 3, D3D12_ELEMENTS_LAYOUT_ARRAY, {.InstanceDescs = up + 512}};
    if (build(&top, TOP, ROOM, 0, NULL, 0)) return 1;
    uav_barrier();

    // The heap: 0 the structure, 1 the texture, 8 and 9 the local table's two buffers.
    UINT step = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu;
    cpu = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(g.heap);
    D3D12_GPU_DESCRIPTOR_HANDLE gpu;
    gpu = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(g.heap);
    D3D12_SHADER_RESOURCE_VIEW_DESC view = {.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE,
        .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, .RaytracingAccelerationStructure = {at + TOP}};
    ID3D12Device_CreateShaderResourceView(d, NULL, &view, cpu);
    ID3D12Device_CreateShaderResourceView(d, g.table, NULL, (D3D12_CPU_DESCRIPTOR_HANDLE){cpu.ptr + step});
    for (UINT k = 0; k < 2; ++k) {
        D3D12_SHADER_RESOURCE_VIEW_DESC typed = {.Format = DXGI_FORMAT_R32_UINT, .ViewDimension = D3D12_SRV_DIMENSION_BUFFER,
            .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, .Buffer = {.FirstElement = 256 + 4 + 2 * k, .NumElements = 2}};
        ID3D12Device_CreateShaderResourceView(d, g.upload, &typed, (D3D12_CPU_DESCRIPTOR_HANDLE){cpu.ptr + (8 + k) * step});
    }
    // The records: raygen; miss sky, clear; callable unused, doubled; hit groups solid, box, holed. Constants, then a buffer's address, a table.
    const uint32_t tints[8] = {0, 201, 211, 0, 222, 301, 311, 321};
    for (int k = 0; k < 8; ++k) {
        uint8_t *record = g.mapped + 4096 + 64 * k;
        uint32_t constants[3] = {tints[k], k == 7, 203};
        UINT64 rest[2] = {up + 1024, gpu.ptr + 8 * step};
        memcpy(record, identifiers[k], 32);
        memcpy(record + 32, constants, 12);
        memcpy(record + 48, rest, 16);
    }

    const int first[4] = {1, 2, 3, 0};
    memset(g.read, 0xcd, 4096);
    if (launch(0, up + 4096) || check(first, __LINE__)) return 1;
    memset(g.read, 0xcd, 4096);
    if (launch(at + TOP, up + 4096) || check(first, __LINE__)) return 1;

    size_t cs_size = 0;
    void *cs = read_file(argv[4], &cs_size);
    EXPECT(cs);
    int tier11 = options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1;
    if (queries(first, cs, cs_size, at + TOP, tier11 || getenv("TEZHIP_EXPECT_RAY_QUERIES"))) return 1;
    if (tier11 && newer(first, &desc, up, up + 4096, lib, lib_size, &locals)) return 1;

    // The first structure's sizes; a compacted copy of it and a clone of the box's, which the top level then names.
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION, .Transition = {g.result, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList4_ResourceBarrier(g.list, 1, &b);
    ID3D12GraphicsCommandList4_CopyBufferRegion(g.list, g.readback, 4096, g.result, 4096, 16);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    ID3D12GraphicsCommandList4_ResourceBarrier(g.list, 1, &b);
    if (submit()) return 1;
    const UINT64 *sizes = (const UINT64 *)(g.read + 4096);
    EXPECT(sizes[0] && sizes[0] <= sizes[1] && sizes[1] <= ROOM);
    ID3D12GraphicsCommandList4_CopyRaytracingAccelerationStructure(g.list, at + COMPACT, at + SOLID, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
    ID3D12GraphicsCommandList4_CopyRaytracingAccelerationStructure(g.list, at + CLONE, at + BOX, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_CLONE);
    uav_barrier();
    // Updated in place: the instances over the copies, the first two exchanged, the third gone past the launch.
    instances[0].AccelerationStructure = at + COMPACT;
    instances[1].AccelerationStructure = at + CLONE;
    instances[0].Transform[0][3] = 4;
    instances[1].Transform[0][3] = 0;
    instances[2].Transform[1][3] = 40;
    if (build(&top, TOP, ROOM, 1, NULL, 0)) return 1;
    uav_barrier();
    const int second[4] = {2, 1, 0, 0};
    memset(g.read, 0xcd, 4096);
    if (launch(0, up + 4096) || check(second, __LINE__)) return 1;

    // Built over at the same address, over fewer instances and pointers to them, a smaller one's memory reused twice.
    for (int round = 0; round < 2; ++round) {
        UINT64 pointers[2] = {up + 512 + 64 * 2, up + 512};
        memcpy(g.mapped + 2048, pointers, sizeof pointers);
        instances[2].Transform[1][3] = 4;
        instances[2].InstanceID = 7;
        instances[0].Transform[0][3] = 0;
        instances[0].InstanceMask = round ? 0xff : 0;
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS fewer = {D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL, 0, 1, D3D12_ELEMENTS_LAYOUT_ARRAY,
            {.InstanceDescs = up + 512}};
        if (build(&fewer, TOP, ROOM, 0, NULL, 0)) return 1;
        uav_barrier();
        const int third[4] = {round ? 1 : 0, 0, 0, 0};
        memset(g.read, 0xcd, 4096);
        if (launch(at + TOP, up + 4096) || check(third, __LINE__)) return 1;
    }

    // Serialized: its size and bottom levels, the driver's identifier, and back in another place.
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC serial = {info_at + 16, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_SERIALIZATION};
    D3D12_GPU_VIRTUAL_ADDRESS source = at + TOP;
    ID3D12GraphicsCommandList4_EmitRaytracingAccelerationStructurePostbuildInfo(g.list, &serial, 1, &source);
    ID3D12GraphicsCommandList4_CopyRaytracingAccelerationStructure(g.list, info_at + 4096, at + TOP, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_SERIALIZE);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    ID3D12GraphicsCommandList4_ResourceBarrier(g.list, 1, &b);
    ID3D12GraphicsCommandList4_CopyBufferRegion(g.list, g.readback, 4096, g.result, 4096, 8192);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    ID3D12GraphicsCommandList4_ResourceBarrier(g.list, 1, &b);
    if (submit()) return 1;
    D3D12_SERIALIZED_RAYTRACING_ACCELERATION_STRUCTURE_HEADER header;
    memcpy(&header, g.read + 8192, sizeof header);
    EXPECT(sizes[2] >= sizeof header && header.SerializedSizeInBytesIncludingHeader == sizes[2] && sizes[3] == 1);
    EXPECT(header.NumBottomLevelAccelerationStructurePointersAfterHeader == 1 && header.DeserializedSizeInBytes);
    EXPECT(ID3D12Device5_CheckDriverMatchingIdentifier(g.d, D3D12_SERIALIZED_DATA_RAYTRACING_ACCELERATION_STRUCTURE, &header.DriverMatchingIdentifier) ==
           D3D12_DRIVER_MATCHING_IDENTIFIER_COMPATIBLE_WITH_DEVICE);
    header.DriverMatchingIdentifier.DriverOpaqueGUID.Data1 ^= 1;
    EXPECT(ID3D12Device5_CheckDriverMatchingIdentifier(g.d, D3D12_SERIALIZED_DATA_RAYTRACING_ACCELERATION_STRUCTURE, &header.DriverMatchingIdentifier) !=
           D3D12_DRIVER_MATCHING_IDENTIFIER_COMPATIBLE_WITH_DEVICE);
    ID3D12GraphicsCommandList4_CopyRaytracingAccelerationStructure(g.list, at + AGAIN, info_at + 4096, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_DESERIALIZE);
    uav_barrier();
    const int fourth[4] = {1, 0, 0, 0};
    memset(g.read, 0xcd, 4096);
    if (launch(at + AGAIN, up + 4096) || check(fourth, __LINE__)) return 1;

    // A bottom level the same way, cloned from where it came back, under a new top level.
    // It comes back at the buffer's end: its size being in the blob alone, its Vulkan object takes the rest of the buffer.
    UINT64 blob = ID3D12Resource_GetGPUVirtualAddress(g.result) + 16384;
    ID3D12GraphicsCommandList4_CopyRaytracingAccelerationStructure(g.list, blob, at + COMPACT, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_SERIALIZE);
    uav_barrier();
    ID3D12GraphicsCommandList4_CopyRaytracingAccelerationStructure(g.list, at + LAST, blob, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_DESERIALIZE);
    uav_barrier();
    ID3D12GraphicsCommandList4_CopyRaytracingAccelerationStructure(g.list, at + BOX, at + LAST, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_CLONE);
    uav_barrier();
    for (int round = 0; round < 2; ++round) {
        instances[0].AccelerationStructure = at + (round ? BOX : LAST);
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS one = {D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL, 0, 1, D3D12_ELEMENTS_LAYOUT_ARRAY,
            {.InstanceDescs = up + 512}};
        if (build(&one, TOP, ROOM, 0, NULL, 0)) return 1;
        uav_barrier();
        memset(g.read, 0xcd, 4096);
        if (launch(at + TOP, up + 4096) || check(fourth, __LINE__)) return 1;
    }

    // Rebuild a large bottom level in place, then use the space it freed. A write
    // just past the smaller build must not retire it along with the old one.
    enum { REUSED = AGAIN + ROOM, MANY = 64 };
    D3D12_RAYTRACING_GEOMETRY_DESC quads[MANY];
    for (UINT k = 0; k < MANY; ++k) quads[k] = solid_geometry;
    bottom.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    bottom.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;
    bottom.pGeometryDescs = quads;
    bottom.NumDescs = MANY;
    if (build(&bottom, REUSED, LAST - REUSED, 0, NULL, 0)) return 1;
    uav_barrier();
    if (submit()) return 1;
    bottom.NumDescs = 1;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO small = {0};
    ID3D12Device5_GetRaytracingAccelerationStructurePrebuildInfo(g.d, &bottom, &small);
    UINT64 neighbor = REUSED + ((small.ResultDataMaxSizeInBytes + 255) & ~255ull);
    EXPECT(neighbor > REUSED && neighbor < LAST);
    if (build(&bottom, REUSED, neighbor - REUSED, 0, NULL, 0)) return 1;
    uav_barrier();
    // An update recorded before this list executes must see the smaller build.
    if (build(&bottom, REUSED, neighbor - REUSED, 1, NULL, 0)) return 1;
    uav_barrier();
    if (build(&bottom, neighbor, LAST - neighbor, 0, NULL, 0)) return 1;
    uav_barrier();
    if (submit()) return 1;
    ID3D12GraphicsCommandList4_CopyRaytracingAccelerationStructure(g.list, at + BOX, at + REUSED, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_CLONE);
    uav_barrier();
    top.NumDescs = 1;
    if (build(&top, TOP, ROOM, 0, NULL, 0)) return 1;
    uav_barrier();
    memset(g.read, 0xcd, 4096);
    if (launch(at + TOP, up + 4096) || check(fourth, __LINE__)) return 1;

    // Null: a descriptor of address 0, whose rays all miss.
    view.RaytracingAccelerationStructure.Location = 0;
    ID3D12Device_CreateShaderResourceView(d, NULL, &view, cpu);
    const int none[4] = {0, 0, 0, 0};
    memset(g.read, 0xcd, 4096);
    if (launch(0, up + 4096) || check(none, __LINE__)) return 1;

    ID3D12StateObjectProperties_Release(properties);
    ID3D12StateObject_Release(collection);
    EXPECT(ID3D12StateObject_Release(g.object) == 0);
    ID3D12Resource *resources[7] = {g.upload, g.structures, g.scratch, g.result, g.readback, g.table};
    for (int k = 0; k < 6; ++k) EXPECT(ID3D12Resource_Release(resources[k]) == 0);
    ID3D12DescriptorHeap_Release(g.heap);
    ID3D12GraphicsCommandList4_Release(g.list);
    ID3D12CommandAllocator_Release(g.allocator);
    ID3D12CommandQueue_Release(g.queue);
    ID3D12Fence_Release(g.fence);
    ID3D12RootSignature_Release(g.root);
    ID3D12RootSignature_Release(local);
    EXPECT(ID3D12Device5_Release(g.d) == 0);
    printf("rays: tier %d.%d\n", options.RaytracingTier / 10, options.RaytracingTier % 10);
    return 0;
}
