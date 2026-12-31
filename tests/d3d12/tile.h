#include "../scene/tile.h"
#include "../scene/timing.h"

static ID3D12Resource *tileResource(ID3D12Device *d, UINT w, UINT h, D3D12_HEAP_TYPE heap,
                                    D3D12_RESOURCE_STATES state, BOOL color) {
    D3D12_HEAP_PROPERTIES props = {.Type = heap, .CreationNodeMask = 1, .VisibleNodeMask = 1};
    D3D12_RESOURCE_DESC desc = {
        .Dimension = h ? D3D12_RESOURCE_DIMENSION_TEXTURE2D : D3D12_RESOURCE_DIMENSION_BUFFER,
        .Width = w,
        .Height = h ? h : 1,
        .DepthOrArraySize = 1,
        .MipLevels = 1,
        .Format = h ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_UNKNOWN,
        .SampleDesc = {1, 0},
        .Layout = h ? D3D12_TEXTURE_LAYOUT_UNKNOWN : D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
        .Flags = color ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE};
    ID3D12Resource *r = NULL;
    if (FAILED(ID3D12Device_CreateCommittedResource(d, &props, 0, &desc, state, NULL, &IID_ID3D12Resource,
                                                    (void **)&r)))
        return NULL;
    return r;
}
static ID3D12DescriptorHeap *tileHeap(ID3D12Device *d, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count) {
    D3D12_DESCRIPTOR_HEAP_DESC desc = {
        .Type = type,
        .NumDescriptors = count,
        .Flags = type == D3D12_DESCRIPTOR_HEAP_TYPE_RTV ? 0 : D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    ID3D12DescriptorHeap *h = NULL;
    if (FAILED(ID3D12Device_CreateDescriptorHeap(d, &desc, &IID_ID3D12DescriptorHeap, (void **)&h)))
        return NULL;
    return h;
}
static void tileTransition(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES before,
                           D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                .Transition = {r, 0, before, after}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}
/* Each list records a range of batches. The first list clears the target and the
   last list on the final frame copies it to the readback buffer. */
typedef struct {
    ID3D12GraphicsCommandList *list;
    ID3D12CommandAllocator *allocator;
    unsigned first, end;
    int status;
} TileList;
typedef struct {
    ID3D12PipelineState *pipeline, *alternate;   /* materials: odd draws take `alternate`, the tint shader */
    ID3D12RootSignature *root;
    ID3D12DescriptorHeap *srv, *sampler;
    ID3D12Resource *upload, *color, *readback;
    D3D12_CPU_DESCRIPTOR_HANDLE rt;
    UINT stride;
    enum SceneMode mode;
    unsigned draws, frame, frames, lists;
} TileFrame;
static int recordTileList(const TileFrame *s, TileList *t, unsigned index) {
    ID3D12GraphicsCommandList *l = t->list;
    if (s->frame) {
        EXPECT(ID3D12CommandAllocator_Reset(t->allocator) == S_OK);
        EXPECT(ID3D12GraphicsCommandList_Reset(l, t->allocator, s->pipeline) == S_OK);
    }
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &s->rt, FALSE, NULL);
    if (index == 0) {
        const float black[] = {0, 0, 0, 1};
        ID3D12GraphicsCommandList_ClearRenderTargetView(l, s->rt, black, 0, NULL);
    }
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, s->root);
    ID3D12DescriptorHeap *heaps[] = {s->srv, s->sampler};
    ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 2, heaps);
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(
        l, 1, s->sampler->lpVtbl->GetGPUDescriptorHandleForHeapStart(s->sampler));
    UINT64 address = ID3D12Resource_GetGPUVirtualAddress(s->upload);
    D3D12_VERTEX_BUFFER_VIEW vb = {address, 64, 16};
    D3D12_INDEX_BUFFER_VIEW ib = {address + 64, sizeof(indices), DXGI_FORMAT_R16_UINT};
    ID3D12GraphicsCommandList_IASetVertexBuffers(l, 0, 1, &vb);
    ID3D12GraphicsCommandList_IASetIndexBuffer(l, &ib);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_VIEWPORT viewport = {0, 0, width, height, 0, 1};
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &viewport);
    D3D12_GPU_DESCRIPTOR_HANDLE texture = s->srv->lpVtbl->GetGPUDescriptorHandleForHeapStart(s->srv);
    enum SceneMode mode = s->mode;
    const unsigned passes = mode == Threaded ? s->draws / 256 : 1;
    for (unsigned pass = 0; pass < passes; ++pass)
    for (unsigned i = t->first; i < t->end; ++i) {
        if (mode == Threaded) {
            ID3D12GraphicsCommandList_IASetVertexBuffers(l, 0, 1, &vb);
            ID3D12GraphicsCommandList_IASetIndexBuffer(l, &ib);
        }
        if (mode == Materials)
            ID3D12GraphicsCommandList_SetPipelineState(l, i % 2 ? s->alternate : s->pipeline);
        if (mode == Tinted || mode == Materials) {
            D3D12_GPU_DESCRIPTOR_HANDLE cbv = {texture.ptr + (2 + i) * s->stride};
            ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(l, 2, cbv);
        }
        /* push: the material as eight root constants; dynamic: a root CBV at its slot. */
        if (mode == Pushed) {
            Material material;
            scene_tint(i, &material);
            ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 2, 8, &material, 0);
        }
        if (mode == Dynamic)
            ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(l, 2, address + 2048 + i * 256);
        SceneBatch batch = scene_batch(mode, s->draws, i);
        D3D12_GPU_DESCRIPTOR_HANDLE view = {texture.ptr + batch.texture * s->stride};
        if ((pass == 0 && i == t->first) || mode != ScissorOnly)
            ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(l, 0, view);
        D3D12_RECT scissor = {(LONG)batch.x, (LONG)batch.y, (LONG)(batch.x + batch.w), (LONG)(batch.y + batch.h)};
        ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &scissor);
        for (unsigned long draw = 0; draw < batch.repeats; ++draw)
            ID3D12GraphicsCommandList_DrawIndexedInstanced(l, 6, 1, 0, 0, 0);
    }
    if (s->frame + 1 == s->frames && index + 1 == s->lists) {
        tileTransition(l, s->color, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION dst = {
            .pResource = s->readback,
            .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
            .PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, width, height, 1, 256}}};
        D3D12_TEXTURE_COPY_LOCATION src = {.pResource = s->color};
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &dst, 0, 0, 0, &src, NULL);
    }
    HRESULT closed = ID3D12GraphicsCommandList_Close(l);
    if (FAILED(closed))
        fprintf(stderr, "Close: %08x\n", (unsigned)closed);
    EXPECT(closed == S_OK);
    return 0;
}
/* Workers stay alive across frames so the timed recording excludes thread creation.
   Each frame bumps the generation; the main thread records list 0 itself. */
typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t start, done;
    unsigned generation, remaining;
    int quit;
    const TileFrame *frame;
    TileList *lists;
} TileCrew;
typedef struct {
    TileCrew *crew;
    unsigned index;
} TileWorker;
static void *tileWorker(void *context) {
    TileWorker *w = context;
    TileCrew *c = w->crew;
    unsigned seen = 0;
    for (;;) {
        if (pthread_mutex_lock(&c->mutex))
            abort();
        while (c->generation == seen && !c->quit)
            if (pthread_cond_wait(&c->start, &c->mutex))
                abort();
        int quit = c->quit;
        seen = c->generation;
        if (pthread_mutex_unlock(&c->mutex))
            abort();
        if (quit)
            return NULL;
        c->lists[w->index].status = recordTileList(c->frame, &c->lists[w->index], w->index);
        if (pthread_mutex_lock(&c->mutex))
            abort();
        if (--c->remaining == 0 && pthread_cond_signal(&c->done))
            abort();
        if (pthread_mutex_unlock(&c->mutex))
            abort();
    }
}
static unsigned scene_threads(enum SceneMode mode) {
    if (mode != Threaded)
        return 1;
    const char *value = getenv("TEZHIP_SCENE_THREADS");
    unsigned count = value ? (unsigned)strtoul(value, NULL, 10) : 4;
    if (count < 1 || count > 8) {
        fprintf(stderr, "TEZHIP_SCENE_THREADS must be 1 to 8\n");
        exit(2);
    }
    return count;
}
/* Windowless layers (tests/vulkan/layer.m), for the present scene. */
void *layer_metal(double width, double height);
void layer_release(void *layer);

/* The present scene's swap chain: two B8G8R8A8 buffers on a windowless layer, presented after each
 * frame's execution at interval 0 (Tezhip's DXGI, libtezhip_dxgi). */
typedef struct {
    IDXGIFactory2 *factory;
    void *layer;
    HWND window;
    IDXGISwapChain1 *swapchain;
} TilePresent;
static int presentOpen(TilePresent *p, ID3D12CommandQueue *q) {
    EXPECT(CreateDXGIFactory2(0, &IID_IDXGIFactory2, (void **)&p->factory) == S_OK);
    p->layer = layer_metal(64, 64);
    EXPECT(p->layer && tezhip_dxgi_window_from_layer(p->layer, &p->window) == S_OK);
    DXGI_SWAP_CHAIN_DESC1 desc = {.Width = 64, .Height = 64, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = {1, 0},
                                  .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2,
                                  .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
    EXPECT(p->factory->lpVtbl->CreateSwapChainForHwnd(p->factory, (IUnknown *)q, p->window, &desc, NULL, NULL, &p->swapchain) ==
           S_OK);
    return 0;
}
static int presentClose(TilePresent *p) {
    EXPECT(p->swapchain->lpVtbl->Release(p->swapchain) == 0);
    EXPECT(tezhip_dxgi_window_release(p->window) == S_OK);
    layer_release(p->layer);
    EXPECT(p->factory->lpVtbl->Release(p->factory) == 0);
    return 0;
}

static int renderTile(ID3D12Device *d, ID3D12RootSignature *root, ID3D12PipelineState *pipeline,
                      ID3D12PipelineState *alternate, int volatileTables, unsigned draws, int timing) {
    enum SceneMode mode = scene_mode();
    ID3D12Resource *upload = tileResource(d, 2048 + (mode == Tinted || mode == Materials || mode == Dynamic ? 256 * 256 : 0), 0,
                                          D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, FALSE);
    ID3D12Resource *readback =
        tileResource(d, height * 256, 0, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, FALSE);
    ID3D12Resource *color =
        tileResource(d, width, height, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, TRUE);
    ID3D12Resource *images[2];
    for (unsigned i = 0; i < 2; ++i)
        images[i] = tileResource(d, 2, 2, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, FALSE);
    EXPECT(upload && readback && color && images[0] && images[1]);
    uint8_t *bytes;
    EXPECT(ID3D12Resource_Map(upload, 0, NULL, (void **)&bytes) == S_OK);
    for (unsigned i = 0; i < 4; ++i)
        memcpy(bytes + 16 * i, vertices[i], 8);
    memcpy(bytes + 64, indices, sizeof(indices));
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned y = 0; y < 2; ++y)
            memcpy(bytes + 512 + i * 512 + y * 256, tiles[i] + y * 2, 8);
    if (mode == Tinted || mode == Materials || mode == Dynamic)
        for (unsigned i = 0; i < 256; ++i)
            scene_tint(i, (Material *)(bytes + 2048 + i * 256));
    ID3D12Resource_Unmap(upload, 0, NULL);
    ID3D12DescriptorHeap *rtv = tileHeap(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1),
                         *srv = tileHeap(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, mode == Tinted || mode == Materials ? 258 : 2),
                         *sampler = tileHeap(d, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1);
    EXPECT(rtv && srv && sampler);
    D3D12_CPU_DESCRIPTOR_HANDLE rt = rtv->lpVtbl->GetCPUDescriptorHandleForHeapStart(rtv);
    ID3D12Device_CreateRenderTargetView(d, color, NULL, rt);
    UINT stride = ID3D12Device_GetDescriptorHandleIncrementSize(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE view = srv->lpVtbl->GetCPUDescriptorHandleForHeapStart(srv);
    ID3D12Resource *second = images[volatileTables ? 0 : 1];
    if (!timing && getenv("TEZHIP_TEST_THREADS")) {
        // Copy from non-adjacent CPU descriptors. Release the source heap
        // before submitting so that other workers may reuse its storage.
        const D3D12_DESCRIPTOR_HEAP_TYPE type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        D3D12_DESCRIPTOR_HEAP_DESC cpu = {.Type = type, .NumDescriptors = 3};
        ID3D12DescriptorHeap *staging = NULL;
        EXPECT(ID3D12Device_CreateDescriptorHeap(d, &cpu, &IID_ID3D12DescriptorHeap, (void **)&staging) == S_OK);
        D3D12_CPU_DESCRIPTOR_HANDLE first = staging->lpVtbl->GetCPUDescriptorHandleForHeapStart(staging);
        D3D12_CPU_DESCRIPTOR_HANDLE last = {first.ptr + 2 * stride};
        ID3D12Device_CreateShaderResourceView(d, images[0], NULL, last);
        ID3D12Device_CreateShaderResourceView(d, second, NULL, first);
        ID3D12Device_CopyDescriptorsSimple(d, 1, view, last, type);
        view.ptr += stride;
        ID3D12Device_CopyDescriptors(d, 1, &view, NULL, 1, &first, NULL, type);
        ID3D12DescriptorHeap_Release(staging);
    } else {
        ID3D12Device_CreateShaderResourceView(d, images[0], NULL, view);
        view.ptr += stride;
        ID3D12Device_CreateShaderResourceView(d, second, NULL, view);
    }
    if (mode == Tinted || mode == Materials) {
        D3D12_CPU_DESCRIPTOR_HANDLE cbv = view;
        UINT64 base = ID3D12Resource_GetGPUVirtualAddress(upload) + 2048;
        for (unsigned i = 0; i < 256; ++i) {
            cbv.ptr += stride;
            D3D12_CONSTANT_BUFFER_VIEW_DESC desc = {base + i * 256, 256};
            ID3D12Device_CreateConstantBufferView(d, &desc, cbv);
        }
    }
    D3D12_SAMPLER_DESC sampling = {.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT,
                                   .AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
                                   .AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
                                   .AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
                                   .ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS,
                                   .MaxLOD = 1};
    ID3D12Device_CreateSampler(d, &sampling, sampler->lpVtbl->GetCPUDescriptorHandleForHeapStart(sampler));
    ID3D12CommandQueue *q;
    ID3D12Fence *f;
    D3D12_COMMAND_QUEUE_DESC queue = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &queue, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    const unsigned lists = scene_threads(mode);
    TileList recorded[8] = {0};
    const unsigned batches = batch_count(mode, draws);
    for (unsigned k = 0; k < lists; ++k) {
        EXPECT(ID3D12Device_CreateCommandAllocator(d, queue.Type, &IID_ID3D12CommandAllocator,
                                                   (void **)&recorded[k].allocator) == S_OK);
        EXPECT(ID3D12Device_CreateCommandList(d, 0, queue.Type, recorded[k].allocator, pipeline,
                                              &IID_ID3D12GraphicsCommandList, (void **)&recorded[k].list) == S_OK);
        recorded[k].first = k * batches / lists;
        recorded[k].end = (k + 1) * batches / lists;
    }
    EXPECT(ID3D12Device_CreateFence(d, 0, 0, &IID_ID3D12Fence, (void **)&f) == S_OK);
    TilePresent presenting = {0};
    if (mode == Presented)
        EXPECT(presentOpen(&presenting, q) == 0);
    ID3D12GraphicsCommandList *l = recorded[0].list;
    for (unsigned i = 0; i < 2; ++i) {
        D3D12_TEXTURE_COPY_LOCATION src = {
            .pResource = upload,
            .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
            .PlacedFootprint = {512 + i * 512, {DXGI_FORMAT_R8G8B8A8_UNORM, 2, 2, 1, 256}}};
        D3D12_TEXTURE_COPY_LOCATION dst = {.pResource = images[i]};
        ID3D12GraphicsCommandList_CopyTextureRegion(l, &dst, 0, 0, 0, &src, NULL);
        tileTransition(l, images[i], D3D12_RESOURCE_STATE_COPY_DEST,
                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    /* TEZHIP_SCENE_FRAMES: more timed frames, for a profiler. */
    const char *more = getenv("TEZHIP_SCENE_FRAMES");
    const unsigned frames = timing ? (more ? (unsigned)strtoul(more, NULL, 10) : 12) : 1;
    TileFrame state = {pipeline, alternate, root, srv, sampler, upload, color, readback, rt, stride, mode, draws, 0, frames,
                       lists};
    TileCrew crew = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0,
                     &state, recorded};
    TileWorker workers[8];
    pthread_t threads[8];
    for (unsigned k = 1; k < lists; ++k) {
        workers[k] = (TileWorker){&crew, k};
        if (pthread_create(&threads[k], NULL, tileWorker, &workers[k]))
            abort();
    }
    for (unsigned frame = 0; frame < frames; ++frame) {
        uint64_t begin = sample_ticks();
        if (pthread_mutex_lock(&crew.mutex))
            abort();
        state.frame = frame;
        ++crew.generation;
        crew.remaining = lists - 1;
        if (pthread_cond_broadcast(&crew.start) || pthread_mutex_unlock(&crew.mutex))
            abort();
        recorded[0].status = recordTileList(&state, &recorded[0], 0);
        if (pthread_mutex_lock(&crew.mutex))
            abort();
        while (crew.remaining)
            if (pthread_cond_wait(&crew.done, &crew.mutex))
                abort();
        if (pthread_mutex_unlock(&crew.mutex))
            abort();
        for (unsigned k = 0; k < lists; ++k)
            EXPECT(recorded[k].status == 0);
        if (!frame && volatileTables)
            ID3D12Device_CreateShaderResourceView(d, images[1], NULL, view);
        ID3D12CommandList *submitted_lists[8];
        for (unsigned k = 0; k < lists; ++k)
            submitted_lists[k] = (ID3D12CommandList *)recorded[k].list;
        uint64_t recorded_at = sample_ticks();
        ID3D12CommandQueue_ExecuteCommandLists(q, lists, submitted_lists);
        // The present scene's submission includes the present.
        if (mode == Presented)
            EXPECT(presenting.swapchain->lpVtbl->Present(presenting.swapchain, 0, 0) == S_OK);
        uint64_t submitted = sample_ticks();
        EXPECT(ID3D12CommandQueue_Signal(q, f, frame + 1) == S_OK &&
               ID3D12Fence_SetEventOnCompletion(f, frame + 1, NULL) == S_OK);
        if (timing)
            frame_sample("d3d12", draws, frame, begin, recorded_at, submitted);
    }
    if (pthread_mutex_lock(&crew.mutex))
        abort();
    crew.quit = 1;
    if (pthread_cond_broadcast(&crew.start) || pthread_mutex_unlock(&crew.mutex))
        abort();
    for (unsigned k = 1; k < lists; ++k)
        if (pthread_join(threads[k], NULL))
            abort();
    EXPECT(ID3D12Resource_Map(readback, 0, NULL, (void **)&bytes) == S_OK);
    EXPECT(check_pixels(bytes, 256, draws, mode) == 0);
    ID3D12Resource_Unmap(readback, 0, NULL);
    for (unsigned k = 0; k < lists; ++k) {
        ID3D12GraphicsCommandList_Release(recorded[k].list);
        ID3D12CommandAllocator_Release(recorded[k].allocator);
    }
    if (mode == Presented)
        EXPECT(presentClose(&presenting) == 0);
    ID3D12CommandQueue_Release(q);
    ID3D12Fence_Release(f);
    ID3D12DescriptorHeap_Release(rtv);
    ID3D12DescriptorHeap_Release(srv);
    ID3D12DescriptorHeap_Release(sampler);
    ID3D12Resource_Release(images[0]);
    ID3D12Resource_Release(images[1]);
    ID3D12Resource_Release(color);
    ID3D12Resource_Release(upload);
    ID3D12Resource_Release(readback);
    return 0;
}
