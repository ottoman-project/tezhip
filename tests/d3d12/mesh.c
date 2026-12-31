// Mesh and amplification shaders on an 8 x 4 target: mesh.ms.hlsl's thread
// group g draws the 4 x 4 square at x = 4g as two triangles, VAL (a vertex output) in red and PRIM
// (a primitive output, which the pixel stage packs in VAL's register) in green.
// - DispatchMesh(2, 1, 1) of a mesh stage alone, its base a root constant.
// - An amplification stage's one thread group launching two mesh thread groups, the payload
//   giving their base.
// - ExecuteIndirect of a DISPATCH_MESH signature, and the same predicated away.
// - ExecuteIndirect of a signature setting the root constants before each DispatchMesh: two
//   commands, each drawing one square (k.w its offset) with its own constants.
// - A draw with a mesh pipeline draws nothing.
// - Per-vertex clip distances cut two edges of the first square and a cull distance removes the second.
// Host Vulkan has them where its driver does; MoltenVK does not: OPTIONS7 reports tier 0 there and mesh
// pipelines are refused.
// Arguments: mesh.ms.dxil, mesh_payload.ms.dxil, mesh.as.dxil, mesh.ps.dxil, mesh_distances.ms.dxil.
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdalign.h>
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

enum { W = 8, H = 4, PITCH = 256, CASES = 6 };

#define SUBOBJECT(T)                                                                                           \
    struct {                                                                                                   \
        alignas(void *) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;                                              \
        T value;                                                                                               \
    }

struct mesh_stream {
    SUBOBJECT(ID3D12RootSignature *) root;
    SUBOBJECT(D3D12_SHADER_BYTECODE) as;
    SUBOBJECT(D3D12_SHADER_BYTECODE) ms;
    SUBOBJECT(D3D12_SHADER_BYTECODE) ps;
    SUBOBJECT(struct D3D12_RT_FORMAT_ARRAY) formats;
    SUBOBJECT(D3D12_RASTERIZER_DESC) raster;
    SUBOBJECT(D3D12_DEPTH_STENCIL_DESC) depth;
};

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

static ID3D12Resource *buffer(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 width, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = width, .Height = 1, .DepthOrArraySize = 1,
                                .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *r = NULL;
    if (ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r) != S_OK)
        return NULL;
    return r;
}

// A mesh pipeline of `ms` and `ps`, with `as` when it has a size.
static HRESULT mesh_pipeline(ID3D12Device2 *d2, ID3D12RootSignature *root, D3D12_SHADER_BYTECODE as, D3D12_SHADER_BYTECODE ms,
                             D3D12_SHADER_BYTECODE ps, ID3D12PipelineState **out) {
    struct mesh_stream s;
    memset(&s, 0, sizeof s);
    s.root.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE;
    s.root.value = root;
    s.as.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS;
    s.as.value = as;
    s.ms.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS;
    s.ms.value = ms;
    s.ps.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS;
    s.ps.value = ps;
    s.formats.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS;
    s.formats.value.NumRenderTargets = 1;
    s.formats.value.RTFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    s.raster.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER;
    s.raster.value = (D3D12_RASTERIZER_DESC){.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE};
    s.depth.type = D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL;
    D3D12_PIPELINE_STATE_STREAM_DESC sd = {sizeof s, &s};
    return ID3D12Device2_CreatePipelineState(d2, &sd, &IID_ID3D12PipelineState, (void **)out);
}

// A pixel at (x, y) of square g = x / 4: red VAL = v + g, green PRIM = base + 16g + the primitive
// (pixels whose centres lie on the squares' diagonals may take either primitive); 0 for none.
static int expected(const uint8_t *p, int x, int y, int drawn, uint32_t v, uint32_t base) {
    if (!drawn) return p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0;
    uint32_t g = (uint32_t)x / 4, s = (uint32_t)(x % 4 + y);
    if (p[0] != v + g || p[2] != 0 || p[3] != 255) return 0;
    uint32_t first = base + 16 * g;
    if (s < 3) return p[1] == first;
    if (s > 3) return p[1] == first + 1;
    return p[1] == first || p[1] == first + 1;
}

int main(int argc, char **argv) {
    if (argc != 6) return 2;
    size_t ms_size = 0, mp_size = 0, as_size = 0, ps_size = 0;
    void *ms = read_file(argv[1], &ms_size), *mp = read_file(argv[2], &mp_size), *as = read_file(argv[3], &as_size),
         *ps = read_file(argv[4], &ps_size);
    EXPECT(ms && mp && as && ps);
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    int metal = !target || !strcmp(target, "metal");
    ID3D12Device2 *d2 = NULL;
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device2, (void **)&d2) == S_OK);
    D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7 = {0};
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS7, &options7, sizeof options7) == S_OK);
    // Host Vulkan has them where its driver does (VK_EXT_mesh_shader; MoltenVK has not).
    int meshes = options7.MeshShaderTier == D3D12_MESH_SHADER_TIER_1;
    EXPECT(meshes || (!metal && options7.MeshShaderTier == D3D12_MESH_SHADER_TIER_NOT_SUPPORTED));

    // The root signature (4 root constants at b0) from the mesh stage's container.
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ms, ms_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_SHADER_BYTECODE none = {NULL, 0}, msc = {ms, ms_size}, mpc = {mp, mp_size}, asc = {as, as_size}, psc = {ps, ps_size};
    ID3D12PipelineState *plain = NULL, *amplified = NULL;
    if (!meshes) {
        EXPECT(mesh_pipeline(d2, root, none, msc, psc, &plain) == E_INVALIDARG && !plain);
        ID3D12Device2_Release(d2);
        ID3D12RootSignature_Release(root);
        EXPECT(ID3D12Device_Release(d) == 0);
        printf("mesh: refused on host Vulkan\n");
        return 0;
    }
    EXPECT(mesh_pipeline(d2, root, none, msc, psc, &plain) == S_OK);
    EXPECT(mesh_pipeline(d2, root, asc, mpc, psc, &amplified) == S_OK);
    ID3D12PipelineState *distances = NULL;
    size_t md_size = 0;
    void *md = read_file(argv[5], &md_size);
    EXPECT(md);
    EXPECT(mesh_pipeline(d2, root, none, (D3D12_SHADER_BYTECODE){md, md_size}, psc, &distances) == S_OK);
    free(md);
    // An amplification stage without a mesh stage is refused.
    ID3D12PipelineState *refused = NULL;
    EXPECT(mesh_pipeline(d2, root, asc, none, psc, &refused) == E_INVALIDARG && !refused);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = NULL;
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    ID3D12GraphicsCommandList6 *l6 = NULL;
    ID3D12Fence *f = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_QueryInterface(l, &IID_ID3D12GraphicsCommandList6, (void **)&l6) == S_OK);

    // The render target and its RTV; mesh arguments (2, 1, 1) at 0, a predicate of 0 at 16, and at
    // 64 two commands of root constants (k) and mesh arguments (1, 1, 1), 28 bytes apart.
    D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *rt = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &gpu, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&rt) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *rtvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    ID3D12Device_CreateRenderTargetView(d, rt, NULL, rtv);
    ID3D12Resource *args = buffer(d, D3D12_HEAP_TYPE_UPLOAD, 256, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *readback = buffer(d, D3D12_HEAP_TYPE_READBACK, CASES * PITCH * H, D3D12_RESOURCE_STATE_COPY_DEST);
    EXPECT(args && readback);
    uint32_t *words = NULL;
    EXPECT(ID3D12Resource_Map(args, 0, NULL, (void **)&words) == S_OK);
    memset(words, 0, 256);
    words[0] = 2;
    words[1] = 1;
    words[2] = 1;
    const uint32_t commands[14] = {10, 20, 0, 0, 1, 1, 1, 30, 40, 0, 1, 1, 1, 1};
    memcpy(words + 16, commands, sizeof commands);
    ID3D12Resource_Unmap(args, 0, NULL);
    D3D12_INDIRECT_ARGUMENT_DESC argument = {.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_MESH};
    D3D12_COMMAND_SIGNATURE_DESC sd = {.ByteStride = 12, .NumArgumentDescs = 1, .pArgumentDescs = &argument};
    ID3D12CommandSignature *signature = NULL, *rooted = NULL;
    EXPECT(ID3D12Device_CreateCommandSignature(d, &sd, NULL, &IID_ID3D12CommandSignature, (void **)&signature) == S_OK);
    D3D12_INDIRECT_ARGUMENT_DESC rooted_arguments[2] = {{.Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT},
                                                        {.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_MESH}};
    rooted_arguments[0].Constant.RootParameterIndex = 0;
    rooted_arguments[0].Constant.DestOffsetIn32BitValues = 0;
    rooted_arguments[0].Constant.Num32BitValuesToSet = 4;
    D3D12_COMMAND_SIGNATURE_DESC rsd = {.ByteStride = 28, .NumArgumentDescs = 2, .pArgumentDescs = rooted_arguments};
    EXPECT(ID3D12Device_CreateCommandSignature(d, &rsd, root, &IID_ID3D12CommandSignature, (void **)&rooted) == S_OK);

    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    const float clear[4] = {0, 0, 0, 0};
    // Cases: (k, pipeline, how): 0 mesh alone; 1 amplified; 2 ExecuteIndirect; 3 the predicated
    // ExecuteIndirect and DispatchMesh, and a DrawInstanced, which draw nothing; 4 ExecuteIndirect
    // setting each command's constants (the list's own, set here, read by neither).
    const uint32_t constants[CASES][4] = {{10, 20, 0, 0}, {0, 40, 100, 0}, {50, 60, 0, 0}, {70, 80, 0, 0}, {90, 100, 0, 0}, {30, 40, 0, 0}};
    for (int c = 0; c < CASES; ++c) {
        ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, clear, 0, NULL);
        ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv, FALSE, NULL);
        ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
        ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
        ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
        ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 4, constants[c], 0);
        ID3D12GraphicsCommandList_SetPipelineState(l, c == 1 ? amplified : c == 5 ? distances : plain);
        if (c == 0 || c == 5) ID3D12GraphicsCommandList6_DispatchMesh(l6, 2, 1, 1);
        if (c == 1) ID3D12GraphicsCommandList6_DispatchMesh(l6, 1, 1, 1);
        if (c == 2) ID3D12GraphicsCommandList_ExecuteIndirect(l, signature, 1, args, 0, NULL, 0);
        if (c == 4) ID3D12GraphicsCommandList_ExecuteIndirect(l, rooted, 2, args, 64, NULL, 0);
        if (c == 3) {
            ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ID3D12GraphicsCommandList_DrawInstanced(l, 3, 1, 0, 0);
            ID3D12GraphicsCommandList_SetPredication(l, args, 16, D3D12_PREDICATION_OP_EQUAL_ZERO);
            ID3D12GraphicsCommandList_ExecuteIndirect(l, signature, 1, args, 0, NULL, 0);
            ID3D12GraphicsCommandList6_DispatchMesh(l6, 2, 1, 1);
            ID3D12GraphicsCommandList_SetPredication(l, NULL, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
        }
        D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                          .Transition = {rt, 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE}};
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION dst = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        dst.PlacedFootprint = (D3D12_PLACED_SUBRESOURCE_FOOTPRINT){(UINT64)c * PITCH * H, {DXGI_FORMAT_R8G8B8A8_UNORM, W, H, 1, PITCH}};
        D3D12_TEXTURE_COPY_LOCATION src = {.pResource = rt, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &dst, 0, 0, 0, &src, NULL);
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    }
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l);
    EXPECT(ID3D12CommandQueue_Signal(q, f, 1) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, 1, NULL) == S_OK);

    uint8_t *pixels = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&pixels) == S_OK);
    // Each case's VAL and PRIM bases (k.y and k.x) for the left and right squares; case 4's are each
    // command's.
    const uint32_t vals[CASES][2] = {{20, 20}, {40, 40}, {60, 60}, {0, 0}, {20, 40}, {40, 40}};
    const uint32_t bases[CASES][2] = {{10, 10}, {100, 100}, {50, 50}, {0, 0}, {10, 30}, {30, 30}};
    int failures = 0;
    for (int c = 0; c < CASES; ++c)
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const uint8_t *p = pixels + c * PITCH * H + y * PITCH + x * 4;
                int drawn = c != 3 && (c != 5 || (x >= 1 && x < 4 && y >= 1));
                if (!expected(p, x, y, drawn, vals[c][x / 4], bases[c][x / 4])) {
                    if (failures++ < 8) fprintf(stderr, "case %d pixel (%d, %d): %u %u %u %u\n", c, x, y, p[0], p[1], p[2], p[3]);
                }
            }
    ID3D12Resource_Unmap(readback, 0, NULL);
    EXPECT(failures == 0);

    ID3D12CommandSignature_Release(signature);
    ID3D12CommandSignature_Release(rooted);
    ID3D12Resource_Release(args);
    ID3D12Resource_Release(readback);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12Resource_Release(rt);
    ID3D12GraphicsCommandList6_Release(l6);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12Fence_Release(f);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    ID3D12PipelineState_Release(plain);
    ID3D12PipelineState_Release(amplified);
    ID3D12PipelineState_Release(distances);
    ID3D12RootSignature_Release(root);
    ID3D12Device2_Release(d2);
    EXPECT(ID3D12Device_Release(d) == 0);
    printf("mesh: %d cases\n", CASES);
    return 0;
}
