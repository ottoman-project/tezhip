// Pipelines switched among draws while what they were chosen by changes: 12 pipelines, more than a list remembers, whose input
// layouts read one of three vertex slots; strides, buffers, offsets, topology and single root constants set only where they
// change, in a fixed random order. Each draw covers one cell of an 8 x 8 grid in a color of its own, from vertices no other
// draw has, so a stale pipeline, slot or constant misses its cell or its color.
// A last frame goes round 80 vertex buffers twice, more than a list keeps by address, and between them draws from a placed buffer that
// is released as the list records, and from a larger one placed where it was: at its address, on hosts that give one.
// Arguments: a vertex shader placing a float2 (tests/scene/tile.vert.dxbc) and a pixel shader of root constants' color
// (tests/d3d12/passes.ps_flat.dxbc).
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EXPECT(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
enum { CELLS = 8, SIDE = 64, PITCH = 256, PIPELINES = 12, SLOTS = 3, STRIDES = 3, BLOCK = 256, FRAMES = 3, ROUNDS = 4, APART = 80 };
static const UINT strides[STRIDES] = {8, 16, 28};
static unsigned state = 12345;
static unsigned pick(unsigned n) { state = state * 1103515245u + 12345u; return (state >> 16) % n; }

static D3D12_SHADER_BYTECODE load(const char *path) {
    FILE *file = fopen(path, "rb");
    EXPECT(file);
    void *data = malloc(65536);
    D3D12_SHADER_BYTECODE code = {data, fread(data, 1, 65536, file)};
    fclose(file);
    return code;
}
static ID3D12Resource *resource(ID3D12Device *d, D3D12_HEAP_TYPE type, UINT64 bytes, D3D12_RESOURCE_STATES first) {
    D3D12_HEAP_PROPERTIES heap = {.Type = type};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = bytes, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
                                .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    if (type == D3D12_HEAP_TYPE_DEFAULT)
        desc = (D3D12_RESOURCE_DESC){.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIDE, .Height = SIDE, .DepthOrArraySize = 1,
                                     .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                                     .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    ID3D12Resource *made = NULL;
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, D3D12_HEAP_FLAG_NONE, &desc, first, NULL, &IID_ID3D12Resource, (void **)&made) == S_OK);
    return made;
}

static void set_color(ID3D12GraphicsCommandList *l, unsigned bytes) {
    const float color[4] = {(float)(bytes & 255) / 255, (float)(bytes >> 8 & 255) / 255, (float)(bytes >> 16 & 255) / 255, 1};
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 4, color, 0);
}
// A cell's two triangles, as float2s.
static void cell_vertices(float *at, int cell) {
    for (int v = 0; v < 6; v++) {
        const int corner = v < 3 ? v : (int[]){2, 1, 3}[v - 3];
        at[2 * v] = (float)(cell % CELLS + corner % 2) * 2 / CELLS - 1;
        at[2 * v + 1] = (float)(cell / CELLS + corner / 2) * 2 / CELLS - 1;
    }
}
static ID3D12Resource *placed(ID3D12Device *d, ID3D12Heap *heap, UINT64 bytes, int cell, int first) {
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = bytes, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
                                .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D12Resource *made = NULL;
    float *mapped = NULL;
    EXPECT(ID3D12Device_CreatePlacedResource(d, heap, 0, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void **)&made) == S_OK);
    EXPECT(ID3D12Resource_Map(made, 0, NULL, (void **)&mapped) == S_OK);
    cell_vertices(mapped + 2 * first, cell);
    return made;
}
// The last frame's draws. `kept`: what lives until it is done.
static void draw_apart(ID3D12Device *d, ID3D12GraphicsCommandList *l, ID3D12PipelineState *pipeline, unsigned *expected, ID3D12Resource **kept,
                       ID3D12Heap **heap) {
    D3D12_HEAP_DESC desc = {.SizeInBytes = 65536, .Properties = {.Type = D3D12_HEAP_TYPE_UPLOAD}, .Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS};
    EXPECT(ID3D12Device_CreateHeap(d, &desc, &IID_ID3D12Heap, (void **)heap) == S_OK);
    ID3D12GraphicsCommandList_SetPipelineState(l, pipeline);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const int cells = CELLS * CELLS - 3;
    for (int k = 0; k < APART; k++) {
        float *mapped = NULL;
        kept[k] = resource(d, D3D12_HEAP_TYPE_UPLOAD, BLOCK, D3D12_RESOURCE_STATE_GENERIC_READ);
        EXPECT(ID3D12Resource_Map(kept[k], 0, NULL, (void **)&mapped) == S_OK);
        cell_vertices(mapped, k % cells);
    }
    for (int n = 0; n < 2 * APART; n++) {
        const D3D12_VERTEX_BUFFER_VIEW view = {ID3D12Resource_GetGPUVirtualAddress(kept[n % APART]), BLOCK, 8};
        ID3D12GraphicsCommandList_IASetVertexBuffers(l, 0, 1, &view);
        set_color(l, expected[n % APART % cells] = 0xff000000u | pick(1 << 15) << 8 | pick(256));
        ID3D12GraphicsCommandList_DrawInstanced(l, 6, 1, 0, 0);
    }
    const UINT sizes[3] = {BLOCK, 2048, 8192};
    ID3D12Resource *previous = NULL;
    // The second and third lie past the first's end. The third follows the second in the slot, and the second another buffer.
    for (int k = 0; k < 3; k++) {
        const int first = k * 128, cell = cells + k;
        ID3D12Resource *buffer = placed(d, *heap, sizes[k], cell, first);
        const D3D12_VERTEX_BUFFER_VIEW view = {ID3D12Resource_GetGPUVirtualAddress(buffer), sizes[k], 8};
        if (k == 2) {
            // Where placements share an address, remove an older owner and then a newer
            // one. The remaining buffer must still resolve all the way to its last cell.
            ID3D12Resource_Release(previous);
            ID3D12Resource *small = placed(d, *heap, BLOCK, cells, 0);
            EXPECT(ID3D12Resource_GetGPUVirtualAddress(small));
            ID3D12Resource_Release(small);
        }
        const D3D12_VERTEX_BUFFER_VIEW other = {ID3D12Resource_GetGPUVirtualAddress(kept[0]), BLOCK, 8};
        ID3D12GraphicsCommandList_IASetVertexBuffers(l, 0, 1, &view);
        set_color(l, expected[cell] = 0xff000000u | pick(1 << 15) << 8 | pick(256));
        ID3D12GraphicsCommandList_DrawInstanced(l, 6, 1, first, 0);
        if (k == 0) ID3D12GraphicsCommandList_IASetVertexBuffers(l, 0, 1, &other);
        if (k == 0) ID3D12Resource_Release(buffer);
        else if (k == 1) previous = buffer;
        else kept[APART] = buffer;
    }
}

int main(int argc, char **argv) {
    EXPECT(argc == 3);
    D3D12_SHADER_BYTECODE vs = load(argv[1]), ps = load(argv[2]);
    ID3D12Device *d = NULL;
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    const int metal = !target || !strcmp(target, "metal");
    EXPECT(D3D12CreateDevice(NULL, metal ? D3D_FEATURE_LEVEL_11_0 : TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    ID3D12CommandQueue *q = NULL;
    ID3D12Fence *f = NULL;
    D3D12_COMMAND_QUEUE_DESC queue = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &queue, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);

    D3D12_ROOT_PARAMETER parameter = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, .Constants = {0, 0, 5}};
    D3D12_ROOT_SIGNATURE_DESC signature = {.NumParameters = 1, .pParameters = &parameter,
                                           .Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ID3DBlob *blob = NULL;
    ID3D12RootSignature *root = NULL;
    EXPECT(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, NULL) == S_OK);
    EXPECT(ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature,
                                            (void **)&root) == S_OK);
    ID3D12PipelineState *pipelines[PIPELINES];
    for (int k = 0; k < PIPELINES; k++) {
        D3D12_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, k % SLOTS, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {
            .pRootSignature = root, .VS = vs, .PS = ps, .SampleMask = UINT32_MAX, .InputLayout = {&element, 1},
            .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE},
            .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, .NumRenderTargets = 1,
            .RTVFormats = {DXGI_FORMAT_R8G8B8A8_UNORM}, .SampleDesc = {1, 0}};
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        EXPECT(ID3D12Device_CreateGraphicsPipelineState(d, &desc, &IID_ID3D12PipelineState, (void **)&pipelines[k]) == S_OK);
    }

    // A block of vertices for each cell, stride and topology (a list's six or a strip's four), the bytes between them far outside.
    ID3D12Resource *vertices = resource(d, D3D12_HEAP_TYPE_UPLOAD, (UINT64)CELLS * CELLS * STRIDES * 2 * BLOCK, D3D12_RESOURCE_STATE_GENERIC_READ);
    float *mapped = NULL;
    EXPECT(ID3D12Resource_Map(vertices, 0, NULL, (void **)&mapped) == S_OK);
    for (int k = 0; k < CELLS * CELLS * STRIDES * 2 * BLOCK / 4; k++) mapped[k] = 9;
    for (int cell = 0; cell < CELLS * CELLS; cell++)
        for (int s = 0; s < STRIDES; s++)
            for (int strip = 0; strip < 2; strip++)
                for (int v = 0; v < (strip ? 4 : 6); v++) {
                    const int corner = v < 3 ? v : strip ? 3 : (int[]){2, 1, 3}[v - 3];
                    float *at = mapped + (((cell * STRIDES + s) * 2 + strip) * BLOCK + v * strides[s]) / 4;
                    at[0] = (float)(cell % CELLS + corner % 2) * 2 / CELLS - 1;
                    at[1] = (float)(cell / CELLS + corner / 2) * 2 / CELLS - 1;
                }
    const D3D12_GPU_VIRTUAL_ADDRESS base = ID3D12Resource_GetGPUVirtualAddress(vertices);
    ID3D12Resource *color = resource(d, D3D12_HEAP_TYPE_DEFAULT, 0, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource *readback = resource(d, D3D12_HEAP_TYPE_READBACK, PITCH * SIDE, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    ID3D12DescriptorHeap *heap = NULL;
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &heap_desc, &IID_ID3D12DescriptorHeap, (void **)&heap) == S_OK);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
    ID3D12Device_CreateRenderTargetView(d, color, NULL, rtv);
    ID3D12CommandAllocator *allocator = NULL;
    ID3D12GraphicsCommandList *l = NULL;
    EXPECT(ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocator) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);

    int wrong = 0;
    ID3D12Resource *kept[APART + 1] = {NULL};
    ID3D12Heap *shared = NULL;
    for (int frame = 0; frame <= FRAMES; frame++) {
        if (frame) {
            EXPECT(ID3D12CommandAllocator_Reset(allocator) == S_OK && ID3D12GraphicsCommandList_Reset(l, allocator, NULL) == S_OK);
            D3D12_RESOURCE_BARRIER back = {.Transition = {color, 0, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET}};
            ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &back);
        }
        const float black[4] = {0, 0, 0, 0};
        const D3D12_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
        const D3D12_RECT scissor = {0, 0, SIDE, SIDE};
        ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &rtv, FALSE, NULL);
        ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, black, 0, NULL);
        ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, root);
        ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
        ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
        // What the list holds, so that only changes are set. The constants begin as zeros.
        int pipeline = -1, topology = -1;
        UINT held[5] = {0};
        D3D12_VERTEX_BUFFER_VIEW views[SLOTS] = {{0}};
        ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 5, held, 0);
        unsigned expected[CELLS * CELLS] = {0};
        if (frame == FRAMES) draw_apart(d, l, pipelines[0], expected, kept, &shared);
        for (int n = 0; n < (frame == FRAMES ? 0 : ROUNDS * CELLS * CELLS); n++) {
            const int cell = (int)pick(CELLS * CELLS), s = (int)pick(STRIDES), strip = pick(4) == 0;
            const int next = pick(3) ? (int)pick(3) : (int)pick(PIPELINES), slot = next % SLOTS;
            if (next != pipeline) ID3D12GraphicsCommandList_SetPipelineState(l, pipelines[pipeline = next]);
            if (strip != topology)
                ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, (topology = strip) ? D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP
                                                                                      : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            const D3D12_VERTEX_BUFFER_VIEW view = {base + ((cell * STRIDES + s) * 2 + strip) * BLOCK, BLOCK, strides[s]};
            if (memcmp(&view, &views[slot], sizeof view)) {
                views[slot] = view;
                ID3D12GraphicsCommandList_IASetVertexBuffers(l, slot, 1, &view);
            }
            // The constants that change alone: red and blue at times leave green between them as it is.
            unsigned bytes = 0xff000000u;
            for (int c = 0; c < 3; c++) {
                unsigned value = c == 1 && pick(2) ? held[1] : pick(256);
                const float level = (float)value / 255;
                UINT word;
                memcpy(&word, &level, 4);
                if (c == 1 && value == held[1]) {
                    float green;
                    memcpy(&green, &held[1], 4);
                    bytes |= (unsigned)(green * 255 + 0.5f) << 8;
                    continue;
                }
                if (word != held[c]) ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstant(l, 0, held[c] = word, c);
                bytes |= value << (8 * c);
            }
            const float one = 1;
            UINT alpha;
            memcpy(&alpha, &one, 4);
            if (held[3] != alpha) ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstant(l, 0, held[3] = alpha, 3);
            ID3D12GraphicsCommandList_DrawInstanced(l, strip ? 4 : 6, 1, 0, 0);
            expected[cell] = bytes;
        }
        D3D12_RESOURCE_BARRIER out = {.Transition = {color, 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE}};
        ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &out);
        const D3D12_TEXTURE_COPY_LOCATION from = {.pResource = color};
        const D3D12_TEXTURE_COPY_LOCATION to = {readback, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                                {.PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, SIDE, SIDE, 1, PITCH}}}};
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &to, 0, 0, 0, &from, NULL);
        EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
        ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l);
        EXPECT(ID3D12CommandQueue_Signal(q, f, frame + 1) == S_OK && ID3D12Fence_SetEventOnCompletion(f, frame + 1, NULL) == S_OK);
        const unsigned char *pixels = NULL;
        EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&pixels) == S_OK);
        for (int y = 0; y < SIDE; y++)
            for (int x = 0; x < SIDE; x++) {
                unsigned got;
                memcpy(&got, pixels + y * PITCH + 4 * x, 4);
                const int cell = y / (SIDE / CELLS) * CELLS + x / (SIDE / CELLS);
                if (got != expected[cell] && wrong++ < 8)
                    fprintf(stderr, "frame %d, pixel %d, %d: %08x, not %08x\n", frame, x, y, got, expected[cell]);
            }
        ID3D12Resource_Unmap(readback, 0, NULL);
    }
    for (int k = 0; k <= APART; k++) ID3D12Resource_Release(kept[k]);
    ID3D12Heap_Release(shared);
    printf("switches: %d pixels wrong\n", wrong);
    return wrong != 0;
}
