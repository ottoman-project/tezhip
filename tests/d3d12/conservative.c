// Conservative rasterization and forced sample counts on Metal: two triangles (a sliver under a pixel
// tall, and one with w of 2 and 1) drawn into a 32x32 float target three ways, each checked against the exact answer:
// - plainly, the attribute in red;
// - conservatively (tier 1): exactly the pixels whose squares the triangles touch, the attribute within 1e-3 of the plain
//   draw's where both drew;
// - at a forced sample count of 16 into the single-sampled target (target-independent rasterization), the coverage input's
//   samples counted in red: each pixel's count of Direct3D's 16 standard positions inside its triangle.
// Host Vulkan reports neither and refuses such pipelines. Arguments: conservative.vs.dxil, conservative.ps_attr.dxil and
// conservative.ps_cover.dxil (tests/d3d12/conservative_dxil.py).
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

enum { W = 32, H = 32 };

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

static void put(uint8_t *at, uint32_t value) { memcpy(at, &value, 4); }

// A DXBC container holding one RTS0 part: no parameters, the input assembler's input layout allowed.
static size_t root_signature(uint8_t *out) {
    uint8_t part[24];
    put(part + 0, 1);       // version 1.0
    put(part + 4, 0);       // no parameters
    put(part + 8, 24);
    put(part + 12, 0);      // no static samplers
    put(part + 16, 24);
    put(part + 20, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
    size_t total = 32 + 4 + 8 + sizeof part;
    memcpy(out, "DXBC", 4);
    memset(out + 4, 0, 16);
    put(out + 20, 1);
    put(out + 24, (uint32_t)total);
    put(out + 28, 1);       // one part
    put(out + 32, 36);      // at 36
    memcpy(out + 36, "RTS0", 4);
    put(out + 40, sizeof part);
    memcpy(out + 44, part, sizeof part);
    return total;
}

// Two triangles, clip-space positions and an attribute.
static const float triangles[2][3][5] = {
    {{-0.9f, -0.80f, 0, 1, 0}, {0.9f, -0.78f, 0, 1, 1}, {-0.9f, -0.77f, 0, 1, 0}},
    {{-1.6f, 1.6f, 0, 2, 0}, {0.4f, 0.2f, 0, 1, 1}, {-0.6f, -0.2f, 0, 1, 0.5f}},
};

// Triangle t in pixels.
static void screen(int t, float s[3][2]) {
    for (int k = 0; k < 3; k++) {
        float w = triangles[t][k][3];
        s[k][0] = (triangles[t][k][0] / w * 0.5f + 0.5f) * W;
        s[k][1] = (0.5f - triangles[t][k][1] / w * 0.5f) * H;
    }
}

// Edge i of `s` (opposite corner i) as a*x + b*y + c, positive inside.
static void edge(const float s[3][2], int i, float e[3]) {
    const float *a = s[(i + 1) % 3], *b = s[(i + 2) % 3];
    e[0] = a[1] - b[1]; e[1] = b[0] - a[0]; e[2] = a[0] * b[1] - a[1] * b[0];
    float gx = (s[0][0] + s[1][0] + s[2][0]) / 3, gy = (s[0][1] + s[1][1] + s[2][1]) / 3;
    if (e[0] * gx + e[1] * gy + e[2] < 0) { e[0] = -e[0]; e[1] = -e[1]; e[2] = -e[2]; }
}

// Whether pixel (x, y)'s square meets triangle t.
static int touches(int t, int x, int y) {
    float s[3][2];
    screen(t, s);
    float cx = x + 0.5f, cy = y + 0.5f;
    float mx = fminf(s[0][0], fminf(s[1][0], s[2][0])), Mx = fmaxf(s[0][0], fmaxf(s[1][0], s[2][0]));
    float my = fminf(s[0][1], fminf(s[1][1], s[2][1])), My = fmaxf(s[0][1], fmaxf(s[1][1], s[2][1]));
    if (cx + 0.5f < mx || cx - 0.5f > Mx || cy + 0.5f < my || cy - 0.5f > My) return 0;
    for (int i = 0; i < 3; i++) {
        float e[3];
        edge(s, i, e);
        if (e[0] * cx + e[1] * cy + e[2] + 0.5f * (fabsf(e[0]) + fabsf(e[1])) < 0) return 0;
    }
    return 1;
}

// Direct3D's 16 standard sample positions, in sixteenths of a pixel.
static const int standard16[16][2] = {{1, 1}, {-1, -3}, {-3, 2}, {4, -1}, {-5, -2}, {2, 5}, {5, 3}, {3, -5},
                                      {-2, 6}, {0, -7}, {-4, -6}, {-6, 4}, {-8, 0}, {7, -4}, {6, 7}, {-7, -8}};

// Host Vulkan's rasterizer counts from vertices snapped to 1/256 of a pixel, as Direct3D has them; Metal's stages from the exact ones.
static int snapped;

// How many of pixel (x, y)'s 16 standard positions lie inside triangle t.
static int samples_inside(int t, int x, int y) {
    float s[3][2];
    screen(t, s);
    if (snapped)
        for (int k = 0; k < 6; k++) s[k / 2][k % 2] = roundf(s[k / 2][k % 2] * 256) / 256;
    int count = 0;
    for (int k = 0; k < 16; k++) {
        float px = x + 0.5f + standard16[k][0] / 16.0f, py = y + 0.5f + standard16[k][1] / 16.0f;
        int inside = 1;
        for (int i = 0; i < 3; i++) {
            float e[3];
            edge(s, i, e);
            if (e[0] * px + e[1] * py + e[2] < 0) inside = 0;
        }
        count += inside;
    }
    return count;
}

static ID3D12Device *d;
static ID3D12CommandQueue *q;
static ID3D12Fence *f;
static UINT64 fenced;

// The two triangles drawn through `pipeline` into a cleared target, read back into `out` (W * H * 4 floats).
static int draw(ID3D12PipelineState *pipeline, ID3D12RootSignature *root, ID3D12Resource *vb, float *out) {
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *rt = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL,
                                                &IID_ID3D12Resource, (void **)&rt) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *rtvs = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    ID3D12Device_CreateRenderTargetView(d, rt, NULL, rtv);
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
    UINT64 total = 0;
    ID3D12Device_GetCopyableFootprints(d, &td, 0, 1, 0, &fp, NULL, NULL, &total);
    D3D12_HEAP_PROPERTIES readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC bd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = total, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *readback = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &readback_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&readback) == S_OK);
    ID3D12CommandAllocator *a = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, a, pipeline, &IID_ID3D12GraphicsCommandList,
                                          (void **)&l) == S_OK);
    const float clear[4] = {0, 0, 0, 0};
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, clear, 0, NULL);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv, FALSE, NULL);
    D3D12_VIEWPORT viewport = {0, 0, W, H, 0, 1};
    D3D12_RECT scissor = {0, 0, W, H};
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_VERTEX_BUFFER_VIEW view = {ID3D12Resource_GetGPUVirtualAddress(vb), sizeof triangles, 20};
    ID3D12GraphicsCommandList_IASetVertexBuffers(l, 0, 1, &view);
    ID3D12GraphicsCommandList_DrawInstanced(l, 6, 1, 0, 0);
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {rt, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                               D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
    D3D12_TEXTURE_COPY_LOCATION to = {.pResource = readback, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, .PlacedFootprint = fp};
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = rt, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, .SubresourceIndex = 0};
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, lists);
    EXPECT(ID3D12CommandQueue_Signal(q, f, ++fenced) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, fenced, NULL) == S_OK);
    uint8_t *bytes = NULL;
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    for (unsigned y = 0; y < H; ++y) memcpy(out + 4 * W * y, bytes + fp.Offset + y * fp.Footprint.RowPitch, 16 * W);
    ID3D12Resource_Unmap(readback, 0, NULL);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12Resource_Release(readback);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12Resource_Release(rt);
    return 0;
}

static float images[3][W * H * 4];

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    size_t sizes[3] = {0, 0, 0};
    void *codes[3];
    for (int k = 0; k < 3; k++) {
        codes[k] = read_file(argv[1 + k], &sizes[k]);
        EXPECT(codes[k]);
    }
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    int metal = !target || !strcmp(target, "metal");
    EXPECT(D3D12CreateDevice(NULL, metal ? D3D_FEATURE_LEVEL_11_0 : TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_FEATURE_DATA_D3D12_OPTIONS options;
    EXPECT(ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof options) == S_OK);
    /* Tier 1 on Metal, the host's own on host Vulkan (NVIDIA's 1 or 2; MoltenVK has none). */
    const int able = options.ConservativeRasterizationTier != D3D12_CONSERVATIVE_RASTERIZATION_TIER_NOT_SUPPORTED;
    EXPECT(!metal || options.ConservativeRasterizationTier == D3D12_CONSERVATIVE_RASTERIZATION_TIER_1);

    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    uint8_t blob[128];
    size_t blob_size = root_signature(blob);
    ID3D12RootSignature *root = NULL;
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, blob, blob_size, &IID_ID3D12RootSignature, (void **)&root) == S_OK);
    D3D12_HEAP_PROPERTIES upload = {.Type = D3D12_HEAP_TYPE_UPLOAD};
    D3D12_RESOURCE_DESC vd = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = sizeof triangles, .Height = 1, .DepthOrArraySize = 1,
                              .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *vb = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &upload, D3D12_HEAP_FLAG_NONE, &vd, D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                                &IID_ID3D12Resource, (void **)&vb) == S_OK);
    void *mapped = NULL;
    EXPECT(ID3D12Resource_Map(vb, 0, NULL, &mapped) == S_OK);
    memcpy(mapped, triangles, sizeof triangles);
    ID3D12Resource_Unmap(vb, 0, NULL);

    D3D12_INPUT_ELEMENT_DESC elements[2] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"ATTR", 0, DXGI_FORMAT_R32_FLOAT, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    ID3D12PipelineState *pipelines[3] = {NULL, NULL, NULL};
    for (int k = 0; k < 3; k++) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {.pRootSignature = root,
                                                 .VS = {codes[0], sizes[0]},
                                                 .PS = {codes[k == 2 ? 2 : 1], sizes[k == 2 ? 2 : 1]},
                                                 .BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL,
                                                 .SampleMask = UINT32_MAX,
                                                 .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE,
                                                                     .DepthClipEnable = TRUE},
                                                 .InputLayout = {elements, 2},
                                                 .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
                                                 .NumRenderTargets = 1,
                                                 .RTVFormats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                                 .SampleDesc = {1, 0}};
        if (k == 1) pd.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_ON;
        if (k == 2) pd.RasterizerState.ForcedSampleCount = 16;
        HRESULT made = ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&pipelines[k]);
        EXPECT(k == 0 || able ? made == S_OK : FAILED(made));
    }
    if (!able) {
        ID3D12PipelineState_Release(pipelines[0]);
        printf("conservative: none on this host Vulkan\n");
        return 0;
    }
    snapped = !metal;
    for (int k = 0; k < 3; k++) EXPECT(!draw(pipelines[k], root, vb, images[k]));

    int plain = 0, grown = 0, extra = 0, missing = 0, attributes = 0, counts = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float *a = images[0] + 4 * (y * W + x), *b = images[1] + 4 * (y * W + x), *c = images[2] + 4 * (y * W + x);
            int want = touches(0, x, y) || touches(1, x, y);
            int got = b[1] > 0;
            plain += a[1] > 0;
            grown += got;
            if (got && !want) extra++;
            if (want && !got) missing++;
            if (a[1] > 0 && got && fabsf(a[0] - b[0]) > 1e-3f) attributes++;
            int inside = samples_inside(0, x, y) > 0 ? samples_inside(0, x, y) : samples_inside(1, x, y);
            if ((c[1] > 0 ? (int)c[0] : 0) != inside) {
                if (counts++ < 4) fprintf(stderr, "pixel (%d, %d): %g samples, expected %d\n", x, y, c[1] > 0 ? c[0] : 0, inside);
            }
        }
    printf("conservative: plain %d grown %d, extra %d missing %d, attribute mismatches %d, forced count mismatches %d\n", plain, grown,
           extra, missing, attributes, counts);
    EXPECT(extra == 0 && missing == 0 && attributes == 0 && counts == 0 && grown > plain);

    for (int k = 0; k < 3; k++) ID3D12PipelineState_Release(pipelines[k]);
    ID3D12Resource_Release(vb);
    ID3D12RootSignature_Release(root);
    ID3D12Fence_Release(f);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    for (int k = 0; k < 3; k++) free(codes[k]);
    printf("conservative: ok\n");
    return 0;
}
