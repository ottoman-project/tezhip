#include "../scene/tile.h"
#include "../scene/timing.h"

static ID3D11Texture2D *texture(ID3D11Device *d, UINT w, UINT h, UINT bind, D3D11_USAGE usage,
                                const void *data) {
    D3D11_TEXTURE2D_DESC desc = {.Width = w,
                                 .Height = h,
                                 .MipLevels = 1,
                                 .ArraySize = 1,
                                 .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                 .SampleDesc = {1, 0},
                                 .Usage = usage,
                                 .BindFlags = bind,
                                 .CPUAccessFlags = usage == D3D11_USAGE_STAGING ? D3D11_CPU_ACCESS_READ : 0};
    D3D11_SUBRESOURCE_DATA init = {data, w * 4, 0};
    ID3D11Texture2D *t = NULL;
    if (FAILED(d->lpVtbl->CreateTexture2D(d, &desc, data ? &init : NULL, &t)))
        return NULL;
    return t;
}
static ID3D11Buffer *geometry(ID3D11Device *d, UINT bind, const void *data, UINT size) {
    D3D11_BUFFER_DESC desc = {.ByteWidth = size, .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = bind};
    D3D11_SUBRESOURCE_DATA init = {data, 0, 0};
    ID3D11Buffer *b = NULL;
    if (FAILED(d->lpVtbl->CreateBuffer(d, &desc, &init, &b)))
        return NULL;
    return b;
}
// The threads scene: the grid recorded into deferred contexts on as many threads
// (TEZHIP_SCENE_THREADS, 1 to 8, default 4), each a share of the batches, repeated draws / 256
// times; the immediate context executes their command lists in order. Workers stay alive across
// frames, and the main thread records the first share itself, as tests/d3d12/tile.h does.
typedef struct {
    ID3D11InputLayout *layout;
    ID3D11Buffer *vb, *ib;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11SamplerState *sampler;
    ID3D11RasterizerState *raster;
    ID3D11RenderTargetView *rt;
    ID3D11ShaderResourceView **resources;
    unsigned draws;
    // threads-tint's material buffer, which each draw writes first.
    ID3D11Buffer *material;
} TileShared;
typedef struct {
    ID3D11DeviceContext *deferred;
    ID3D11CommandList *list;
    unsigned first, end;
    int status;
} TileShare;
static int recordShare(const TileShared *s, TileShare *share) {
    ID3D11DeviceContext *c = share->deferred;
    UINT stride = sizeof(vertices[0]), offset = 0;
    c->lpVtbl->IASetInputLayout(c, s->layout);
    c->lpVtbl->IASetVertexBuffers(c, 0, 1, &s->vb, &stride, &offset);
    c->lpVtbl->IASetIndexBuffer(c, s->ib, DXGI_FORMAT_R16_UINT, 0);
    c->lpVtbl->IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->lpVtbl->VSSetShader(c, s->vs, NULL, 0);
    c->lpVtbl->PSSetShader(c, s->ps, NULL, 0);
    c->lpVtbl->PSSetSamplers(c, 0, 1, &s->sampler);
    c->lpVtbl->RSSetState(c, s->raster);
    c->lpVtbl->OMSetRenderTargets(c, 1, &s->rt, NULL);
    D3D11_VIEWPORT vp = {0, 0, width, height, 0, 1};
    c->lpVtbl->RSSetViewports(c, 1, &vp);
    if (s->material)
        c->lpVtbl->PSSetConstantBuffers(c, 0, 1, &s->material);
    for (unsigned pass = 0; pass < s->draws / 256; ++pass) {
        for (unsigned i = share->first; i < share->end; ++i) {
            SceneBatch batch = scene_batch(Threaded, s->draws, i);
            c->lpVtbl->PSSetShaderResources(c, 0, 1, &s->resources[batch.texture]);
            D3D11_RECT sc = {(INT)batch.x, (INT)batch.y, (INT)(batch.x + batch.w), (INT)(batch.y + batch.h)};
            c->lpVtbl->RSSetScissorRects(c, 1, &sc);
            for (unsigned long draw = 0; draw < batch.repeats; ++draw) {
                if (s->material) {
                    D3D11_MAPPED_SUBRESOURCE mapped;
                    EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)s->material, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
                    scene_tint(i, mapped.pData);
                    c->lpVtbl->Unmap(c, (ID3D11Resource *)s->material, 0);
                }
                c->lpVtbl->DrawIndexed(c, 6, 0, 0);
            }
        }
    }
    EXPECT(c->lpVtbl->FinishCommandList(c, 0, &share->list) == S_OK && share->list);
    return 0;
}
typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t start, done;
    unsigned generation, remaining;
    int quit;
    const TileShared *shared;
    TileShare *shares;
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
        c->shares[w->index].status = recordShare(c->shared, &c->shares[w->index]);
        if (pthread_mutex_lock(&c->mutex))
            abort();
        if (--c->remaining == 0 && pthread_cond_signal(&c->done))
            abort();
        if (pthread_mutex_unlock(&c->mutex))
            abort();
    }
}
static unsigned tile_threads(void) {
    const char *value = getenv("TEZHIP_SCENE_THREADS");
    unsigned count = value ? (unsigned)strtoul(value, NULL, 10) : 4;
    if (count < 1 || count > 8) {
        fprintf(stderr, "TEZHIP_SCENE_THREADS must be 1 to 8\n");
        exit(2);
    }
    return count;
}

// The alternate pixel shader is the tint shader that odd draws of the materials scene use.
static int renderTile(ID3D11Device *d, ID3D11DeviceContext *ctx, ID3D11VertexShader *vs, ID3D11PixelShader *ps,
                      ID3D11PixelShader *alternate, const void *code, size_t length, unsigned draws, int timing) {
    ID3D11Texture2D *color = texture(d, width, height, D3D11_BIND_RENDER_TARGET, D3D11_USAGE_DEFAULT, NULL);
    ID3D11Texture2D *staging = texture(d, width, height, 0, D3D11_USAGE_STAGING, NULL);
    EXPECT(color && staging);
    ID3D11RenderTargetView *rt = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)color, NULL, &rt) == S_OK);
    ID3D11ShaderResourceView *resources[2];
    for (unsigned i = 0; i < 2; ++i) {
        ID3D11Texture2D *t = texture(d, 2, 2, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE, tiles[i]);
        EXPECT(t && d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)t, NULL, &resources[i]) == S_OK);
        t->lpVtbl->Release(t);
        ID3D11Resource *owner = NULL;
        resources[i]->lpVtbl->GetResource(resources[i], &owner);
        EXPECT(owner == (ID3D11Resource *)t);
        owner->lpVtbl->Release(owner);
    }
    ID3D11RasterizerState *raster = NULL;
    D3D11_RASTERIZER_DESC rs = {
        .FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_NONE, .DepthClipEnable = 1, .ScissorEnable = 1};
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rs, &raster) == S_OK);
    ID3D11SamplerState *sampler = NULL;
    D3D11_SAMPLER_DESC ss = {.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT,
                             .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
                             .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
                             .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP,
                             .MaxLOD = 1};
    EXPECT(d->lpVtbl->CreateSamplerState(d, &ss, &sampler) == S_OK);
    ID3D11InputLayout *layout = NULL;
    D3D11_INPUT_ELEMENT_DESC element = {
        "position", 0, DXGI_FORMAT_R32G32_FLOAT, 0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA,
        0};
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, code, length, &layout) == S_OK);
    ID3D11Buffer *vb = geometry(d, D3D11_BIND_VERTEX_BUFFER, vertices, sizeof(vertices)),
                 *ib = geometry(d, D3D11_BIND_INDEX_BUFFER, indices, sizeof(indices));
    EXPECT(vb && ib);
    UINT stride = sizeof(vertices[0]), offset = 0;
    D3D11_QUERY_DESC eventDesc = {D3D11_QUERY_EVENT, 0};
    ID3D11Query *event = NULL;
    EXPECT(d->lpVtbl->CreateQuery(d, &eventDesc, &event) == S_OK);
    enum SceneMode mode=scene_mode();
    ID3D11Buffer *constant = NULL;
    ID3D11Buffer *materials[256] = {0};
    EXPECT((mode == Materials) == (alternate != NULL));
    if ((mode == Tinted && timing) || mode == Materials || mode == Copied) {
        for (unsigned i = mode == Materials ? 1 : 0; i < 256; i += mode == Materials ? 2 : 1) {
            Material material;
            scene_tint(i, &material);
            materials[i] = geometry(d, D3D11_BIND_CONSTANT_BUFFER, &material, sizeof(material));
            EXPECT(materials[i]);
        }
    }
    if (mode == Update || mode == Copied) {
        D3D11_BUFFER_DESC desc = {.ByteWidth = sizeof(Material),
                                  .Usage = D3D11_USAGE_DEFAULT,
                                  .BindFlags = D3D11_BIND_CONSTANT_BUFFER};
        EXPECT(d->lpVtbl->CreateBuffer(d, &desc, NULL, &constant) == S_OK);
        ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &constant);
    } else if ((mode == Tinted && !timing) || mode == Discard) {
        D3D11_BUFFER_DESC desc = {.ByteWidth = sizeof(Material),
                                  .Usage = D3D11_USAGE_DYNAMIC,
                                  .BindFlags = D3D11_BIND_CONSTANT_BUFFER,
                                  .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE};
        D3D11_BUFFER_DESC invalid = desc;
        invalid.ByteWidth--;
        EXPECT(d->lpVtbl->CreateBuffer(d, &invalid, NULL, &constant) == E_INVALIDARG && !constant);
        invalid = desc;
        invalid.BindFlags |= D3D11_BIND_VERTEX_BUFFER;
        EXPECT(d->lpVtbl->CreateBuffer(d, &invalid, NULL, &constant) == E_INVALIDARG && !constant);
        EXPECT(d->lpVtbl->CreateBuffer(d, &desc, NULL, &constant) == S_OK);
        ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &constant);
        ID3D11Buffer *bound = NULL;
        ctx->lpVtbl->PSGetConstantBuffers(ctx, 0, 1, &bound);
        EXPECT(bound == constant);
        bound->lpVtbl->Release(bound);
    }
    /* The threads scene's deferred contexts and workers. */
    ID3D11Buffer *material = NULL;
    if (mode == ThreadedTint) {
        D3D11_BUFFER_DESC desc = {.ByteWidth = sizeof(Material), .Usage = D3D11_USAGE_DYNAMIC, .BindFlags = D3D11_BIND_CONSTANT_BUFFER,
                                  .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE};
        EXPECT(d->lpVtbl->CreateBuffer(d, &desc, NULL, &material) == S_OK);
    }
    TileShared shared = {layout, vb, ib, vs, ps, sampler, raster, rt, resources, draws, material};
    TileShare shares[8] = {{0}};
    TileWorker workers[8];
    pthread_t threads[8];
    TileCrew crew = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0, &shared, shares};
    const unsigned crew_size = scene_threaded(mode) ? tile_threads() : 0;
    for (unsigned k = 0; k < crew_size; ++k) {
        EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &shares[k].deferred) == S_OK);
        shares[k].first = 256 * k / crew_size;
        shares[k].end = 256 * (k + 1) / crew_size;
        workers[k] = (TileWorker){&crew, k};
        if (k > 0 && pthread_create(&threads[k], NULL, tileWorker, &workers[k]))
            abort();
    }
    /* Timed runs draw 12 frames, or TEZHIP_SCENE_FRAMES's count (for profiling). */
    const char *frames_wanted = getenv("TEZHIP_SCENE_FRAMES");
    const unsigned frames = timing ? (frames_wanted && atoi(frames_wanted) > 0 ? (unsigned)atoi(frames_wanted) : 12) : 1;
    for (unsigned frame = 0; frame < frames; ++frame) {
        uint64_t begin = sample_ticks();
        ctx->lpVtbl->IASetInputLayout(ctx, layout);
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &stride, &offset);
        ctx->lpVtbl->IASetIndexBuffer(ctx, ib, DXGI_FORMAT_R16_UINT, 0);
        ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
        ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
        ctx->lpVtbl->PSSetSamplers(ctx, 0, 1, &sampler);
        ctx->lpVtbl->RSSetState(ctx, raster);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rt, NULL);
        D3D11_VIEWPORT vp = {0, 0, width, height, 0, 1};
        ctx->lpVtbl->RSSetViewports(ctx, 1, &vp);
        FLOAT black[] = {0, 0, 0, 1};
        ctx->lpVtbl->ClearRenderTargetView(ctx, rt, black);
        if (frame + 1 == frames && !scene_threaded(mode)) {
            ID3D11Buffer *bound = NULL;
            UINT actualStride = 0, actualOffset = 1;
            ctx->lpVtbl->IAGetVertexBuffers(ctx, 0, 1, &bound, &actualStride, &actualOffset);
            EXPECT(bound == vb && stride == actualStride && actualOffset == 0);
            bound->lpVtbl->Release(bound);
            layout->lpVtbl->Release(layout);
            vb->lpVtbl->Release(vb);
            ib->lpVtbl->Release(ib);
            rt->lpVtbl->Release(rt);
            raster->lpVtbl->Release(raster);
            sampler->lpVtbl->Release(sampler);
        }
        if (scene_threaded(mode)) {
            if (pthread_mutex_lock(&crew.mutex))
                abort();
            crew.remaining = crew_size - 1;
            crew.generation++;
            if (pthread_cond_broadcast(&crew.start) || pthread_mutex_unlock(&crew.mutex))
                abort();
            shares[0].status = recordShare(&shared, &shares[0]);
            if (pthread_mutex_lock(&crew.mutex))
                abort();
            while (crew.remaining)
                if (pthread_cond_wait(&crew.done, &crew.mutex))
                    abort();
            if (pthread_mutex_unlock(&crew.mutex))
                abort();
            for (unsigned k = 0; k < crew_size; ++k) {
                EXPECT(shares[k].status == 0);
                ctx->lpVtbl->ExecuteCommandList(ctx, shares[k].list, 0);
                shares[k].list->lpVtbl->Release(shares[k].list);
                shares[k].list = NULL;
            }
        }
        for (unsigned i=0;!scene_threaded(mode) && i<batch_count(mode,draws);++i) {
            if (mode == Materials)
                ctx->lpVtbl->PSSetShader(ctx, i % 2 ? alternate : ps, NULL, 0);
            if (mode == Copied) {
                /* The copy must wait for earlier draws' reads and finish before this draw reads it. */
                ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)constant, (ID3D11Resource *)materials[i]);
            } else if (materials[i]) {
                ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &materials[i]);
            } else if (constant && mode == Update) {
                Material material;
                scene_tint(i, &material);
                ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)constant, 0, NULL, &material, 0, 0);
            } else if (constant) {
                D3D11_MAPPED_SUBRESOURCE mapped;
                EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)constant, 0, D3D11_MAP_WRITE_DISCARD, 0,
                                        &mapped) == S_OK);
                scene_tint(i, mapped.pData);
                ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)constant, 0);
            }
            SceneBatch batch=scene_batch(mode,draws,i);
            if (i==0 || mode!=ScissorOnly)
                ctx->lpVtbl->PSSetShaderResources(ctx,0,1,&resources[batch.texture]);
            D3D11_RECT sc={(INT)batch.x,(INT)batch.y,(INT)(batch.x+batch.w),(INT)(batch.y+batch.h)};
            ctx->lpVtbl->RSSetScissorRects(ctx,1,&sc);
            for (unsigned long draw=0;draw<batch.repeats;++draw)
                ctx->lpVtbl->DrawIndexed(ctx, 6, 0, 0);
        }
        if (frame + 1 == frames) {
            ctx->lpVtbl->ClearState(ctx);
            ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)color);
            color->lpVtbl->Release(color);
            if (scene_threaded(mode)) {
                if (material)
                    material->lpVtbl->Release(material);
                layout->lpVtbl->Release(layout);
                vb->lpVtbl->Release(vb);
                ib->lpVtbl->Release(ib);
                rt->lpVtbl->Release(rt);
                raster->lpVtbl->Release(raster);
                sampler->lpVtbl->Release(sampler);
            }
        }
        ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)event);
        uint64_t recorded = sample_ticks();
        ctx->lpVtbl->Flush(ctx);
        uint64_t submitted = sample_ticks();
        HRESULT hr;
        while ((hr = ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)event, NULL, 0,
                                          D3D11_ASYNC_GETDATA_DONOTFLUSH)) == S_FALSE) {
            struct timespec pause = {0, 100000};
            nanosleep(&pause, NULL);
        }
        EXPECT(hr == S_OK);
        if (timing)
            frame_sample("d3d11", draws, frame, begin, recorded, submitted);
    }
    if (crew_size) {
        if (pthread_mutex_lock(&crew.mutex))
            abort();
        crew.quit = 1;
        if (pthread_cond_broadcast(&crew.start) || pthread_mutex_unlock(&crew.mutex))
            abort();
        for (unsigned k = 0; k < crew_size; ++k) {
            if (k > 0 && pthread_join(threads[k], NULL))
                abort();
            shares[k].deferred->lpVtbl->Release(shares[k].deferred);
        }
    }
    for (unsigned i = 0; i < 2; ++i)
        resources[i]->lpVtbl->Release(resources[i]);
    for (unsigned i = 0; i < 256; ++i)
        if (materials[i])
            materials[i]->lpVtbl->Release(materials[i]);
    if (constant)
        constant->lpVtbl->Release(constant);
    event->lpVtbl->Release(event);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    EXPECT(check_pixels(mapped.pData, mapped.RowPitch, draws, mode) == 0);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    staging->lpVtbl->Release(staging);
    return 0;
}
