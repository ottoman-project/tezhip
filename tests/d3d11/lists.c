/* D3D11 command lists recorded as packets on their deferred contexts (src/d3d11/lists.yugo), drawing
 * tests/d3d11/lists.hlsl's shaders on a 4x1 target, a pixel a draw (its viewport), each draw reading
 * a 1x1 texture tinted by a constant buffer:
 * - a list of draws reading only immutable buffers and textures, executed after its views, its
 *   constant buffer and its context are released, and itself released before its submission;
 * - a list executed twice in one submission and again in the next (blending, so each counts);
 * - lists falling back to their logs: at a map, and at a draw reading a buffer that can change;
 * - the immediate context's state kept or cleared after a list, and a deferred context's state
 *   kept for its next list;
 * - an occlusion query and pipeline statistics counting a list's draws;
 * - a clear in a list;
 * - lists recorded on two threads at once; more lists alive at once than a context's table cache
 *   holds tables for, and lists in turn rewriting the sets of lists gone;
 * - buffers that can change, bound as they are when each list executes: vertex and index buffers
 *   renamed after recording, a dynamic constant buffer mapped before each list, and sets of two,
 *   eight and fourteen constant buffers mixing immutable, default and dynamic ones;
 * - calls executing at their place among a list's packets: a constant buffer mapped before each
 *   draw of one pass (the list executed twice, and the buffer as the immediate context reads it
 *   after), a buffer and a texture updated, a texture copied, a dynamic texture mapped, an
 *   occlusion query begun and ended, and a list executed inside another. */
#include <tezhip/d3d11.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

static void *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/lists.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *bytes = malloc(*size);
    if (fread(bytes, 1, *size, f) != *size) { free(bytes); bytes = NULL; }
    fclose(f);
    return bytes;
}

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
static ID3D11Texture2D *target_texture, *staging_texture;
static ID3D11RenderTargetView *rtv;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps, *ps_many, *ps_two;
static ID3D11InputLayout *layout;
static ID3D11Buffer *vertices, *white;
static ID3D11RasterizerState *raster;
static ID3D11SamplerState *sampler;

#define RED 0xff0000ffu
#define GREEN 0xff00ff00u
#define BLUE 0xffff0000u
#define WHITE 0xffffffffu
#define BLACK 0xff000000u

/* The target's four pixels, as RGBA8. */
static int pixels(unsigned out[4]) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging_texture, (ID3D11Resource *)target_texture);
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging_texture, 0, D3D11_MAP_READ, 0, &mapped) != S_OK) return 1;
    memcpy(out, mapped.pData, 16);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging_texture, 0);
    return 0;
}

static int expect_pixels(int line, unsigned a, unsigned b, unsigned c, unsigned e) {
    unsigned p[4];
    if (pixels(p)) {
        fprintf(stderr, "line %d: map failed\n", line);
        return 1;
    }
    if (p[0] != a || p[1] != b || p[2] != c || p[3] != e) {
        fprintf(stderr, "line %d: pixels %08x %08x %08x %08x, expected %08x %08x %08x %08x\n", line, p[0], p[1], p[2], p[3], a, b, c, e);
        return 1;
    }
    return 0;
}
#define EXPECT_PIXELS(a, b, c, e) EXPECT(!expect_pixels(__LINE__, a, b, c, e))

static void clear(unsigned rgba) {
    const float color[4] = {(rgba & 0xff) / 255.0f, ((rgba >> 8) & 0xff) / 255.0f, ((rgba >> 16) & 0xff) / 255.0f, (rgba >> 24) / 255.0f};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, color);
}

/* A view of a 1x1 immutable texture of `rgba`; the view holds the texture. */
static ID3D11ShaderResourceView *texel(unsigned rgba) {
    D3D11_TEXTURE2D_DESC desc = {1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA init = {&rgba, 4, 4};
    ID3D11Texture2D *texture = NULL;
    ID3D11ShaderResourceView *view = NULL;
    if (d->lpVtbl->CreateTexture2D(d, &desc, &init, &texture) != S_OK) return NULL;
    if (d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)texture, NULL, &view) != S_OK) view = NULL;
    texture->lpVtbl->Release(texture);
    return view;
}

static ID3D11Buffer *tint(D3D11_USAGE usage, float r, float g, float b, float a) {
    const float color[4] = {r, g, b, a};
    D3D11_BUFFER_DESC desc = {16, usage, D3D11_BIND_CONSTANT_BUFFER, usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init = {color, 0, 0};
    ID3D11Buffer *buffer = NULL;
    return d->lpVtbl->CreateBuffer(d, &desc, &init, &buffer) == S_OK ? buffer : NULL;
}

/* Everything a draw needs but its pixel, view and constant buffer, on context `c`. */
static void prepare(ID3D11DeviceContext *c) {
    UINT stride = 12, offset = 0;
    c->lpVtbl->IASetInputLayout(c, layout);
    c->lpVtbl->IASetVertexBuffers(c, 0, 1, &vertices, &stride, &offset);
    c->lpVtbl->IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->lpVtbl->VSSetShader(c, vs, NULL, 0);
    c->lpVtbl->PSSetShader(c, ps, NULL, 0);
    c->lpVtbl->PSSetSamplers(c, 0, 1, &sampler);
    c->lpVtbl->RSSetState(c, raster);
    c->lpVtbl->OMSetRenderTargets(c, 1, &rtv, NULL);
}

/* Pixel `x` drawn on `c` from `view`, tinted by `buffer`. */
static void draw_pixel(ID3D11DeviceContext *c, unsigned x, ID3D11ShaderResourceView *view, ID3D11Buffer *buffer) {
    D3D11_VIEWPORT viewport = {(float)x, 0, 1, 1, 0, 1};
    c->lpVtbl->RSSetViewports(c, 1, &viewport);
    c->lpVtbl->PSSetShaderResources(c, 0, 1, &view);
    c->lpVtbl->PSSetConstantBuffers(c, 0, 1, &buffer);
    c->lpVtbl->Draw(c, 3, 0);
}

static ID3D11DeviceContext *deferred(void) {
    ID3D11DeviceContext *c = NULL;
    return d->lpVtbl->CreateDeferredContext(d, 0, &c) == S_OK ? c : NULL;
}

static ID3D11CommandList *finish(ID3D11DeviceContext *c, BOOL restore) {
    ID3D11CommandList *list = NULL;
    return c->lpVtbl->FinishCommandList(c, restore, &list) == S_OK ? list : NULL;
}

/* A list drawing each pixel from its own view, and the pixels it draws. */
static int static_list(void) {
    ID3D11DeviceContext *c = deferred();
    EXPECT(c);
    const unsigned colors[4] = {RED, GREEN, BLUE, WHITE};
    ID3D11ShaderResourceView *views[4];
    ID3D11Buffer *own = tint(D3D11_USAGE_IMMUTABLE, 1, 1, 1, 1);
    EXPECT(own);
    for (int i = 0; i < 4; ++i) EXPECT((views[i] = texel(colors[i])));
    prepare(c);
    for (unsigned i = 0; i < 4; ++i) draw_pixel(c, i, views[i], own);
    ID3D11CommandList *list = finish(c, FALSE);
    EXPECT(list);
    /* What the list reads, and the context that recorded it, go before it executes. */
    for (int i = 0; i < 4; ++i) views[i]->lpVtbl->Release(views[i]);
    own->lpVtbl->Release(own);
    c->lpVtbl->Release(c);
    clear(BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, FALSE);
    /* The list goes before its submission does. */
    list->lpVtbl->Release(list);
    EXPECT_PIXELS(RED, GREEN, BLUE, WHITE);
    return 0;
}

/* A list adding 64 to pixel 0's red, executed twice in one submission and once more. */
static int executed_again(void) {
    ID3D11DeviceContext *c = deferred();
    ID3D11ShaderResourceView *view = texel(0xff000040u);
    D3D11_BLEND_DESC desc = {0};
    desc.RenderTarget[0] = (D3D11_RENDER_TARGET_BLEND_DESC){TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO,
                                                            D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    ID3D11BlendState *add = NULL;
    EXPECT(c && view && d->lpVtbl->CreateBlendState(d, &desc, &add) == S_OK);
    prepare(c);
    c->lpVtbl->OMSetBlendState(c, add, NULL, 0xffffffff);
    draw_pixel(c, 0, view, white);
    ID3D11CommandList *list = finish(c, FALSE);
    EXPECT(list);
    clear(BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, FALSE);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, FALSE);
    EXPECT_PIXELS(0xff000080u, BLACK, BLACK, BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, TRUE);
    EXPECT_PIXELS(0xff0000c0u, BLACK, BLACK, BLACK);
    list->lpVtbl->Release(list);
    add->lpVtbl->Release(add);
    view->lpVtbl->Release(view);
    c->lpVtbl->Release(c);
    return 0;
}

/* Lists falling back to their logs, at a map and at a draw reading a default buffer. */
static int fallbacks(ID3D11ShaderResourceView *red, ID3D11ShaderResourceView *blue, ID3D11ShaderResourceView *bright) {
    ID3D11DeviceContext *c = deferred();
    ID3D11Buffer *dynamic = tint(D3D11_USAGE_DYNAMIC, 1, 1, 1, 1);
    ID3D11Buffer *green = tint(D3D11_USAGE_DEFAULT, 0, 1, 0, 1);
    EXPECT(c && dynamic && green);
    prepare(c);
    draw_pixel(c, 0, red, white);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)dynamic, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
    const float only_green[4] = {0, 1, 0, 1};
    memcpy(mapped.pData, only_green, 16);
    c->lpVtbl->Unmap(c, (ID3D11Resource *)dynamic, 0);
    draw_pixel(c, 1, bright, dynamic);
    draw_pixel(c, 2, blue, white);
    draw_pixel(c, 3, bright, dynamic);
    ID3D11CommandList *mapped_list = finish(c, FALSE);
    EXPECT(mapped_list);
    clear(BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, mapped_list, FALSE);
    EXPECT_PIXELS(RED, GREEN, BLUE, GREEN);

    prepare(c);
    draw_pixel(c, 0, blue, white);
    draw_pixel(c, 1, bright, green);
    draw_pixel(c, 2, red, white);
    ID3D11CommandList *default_list = finish(c, FALSE);
    EXPECT(default_list);
    clear(BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, default_list, FALSE);
    EXPECT_PIXELS(BLUE, GREEN, RED, BLACK);
    /* The buffer changes after the list is recorded, while a draw of the immediate context's still
     * reads it, so into new storage: the list reads it as it is when it executes. */
    clear(BLACK);
    prepare(ctx);
    draw_pixel(ctx, 3, bright, green);
    const float only_red[4] = {1, 0, 0, 1};
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)green, 0, NULL, only_red, 0, 0);
    ctx->lpVtbl->ExecuteCommandList(ctx, default_list, FALSE);
    EXPECT_PIXELS(BLUE, RED, RED, GREEN);
    default_list->lpVtbl->Release(default_list);
    mapped_list->lpVtbl->Release(mapped_list);
    green->lpVtbl->Release(green);
    dynamic->lpVtbl->Release(dynamic);
    c->lpVtbl->Release(c);
    return 0;
}

/* The immediate context's own state after a list, kept or cleared; a deferred context's state kept
 * for its next list. */
static int states(ID3D11ShaderResourceView *red, ID3D11ShaderResourceView *green, ID3D11ShaderResourceView *bright) {
    ID3D11DeviceContext *c = deferred();
    EXPECT(c);
    prepare(c);
    draw_pixel(c, 0, red, white);
    ID3D11CommandList *list = finish(c, FALSE);
    EXPECT(list);
    prepare(ctx);
    D3D11_VIEWPORT viewport = {3, 0, 1, 1, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &bright);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &white);
    clear(BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, TRUE);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    EXPECT_PIXELS(RED, BLACK, BLACK, WHITE);
    clear(BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, FALSE);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    EXPECT_PIXELS(RED, BLACK, BLACK, BLACK);
    ID3D11PixelShader *bound = (ID3D11PixelShader *)1;
    ctx->lpVtbl->PSGetShader(ctx, &bound, NULL, NULL);
    EXPECT(bound == NULL);
    list->lpVtbl->Release(list);

    prepare(c);
    draw_pixel(c, 1, green, white);
    ID3D11CommandList *first = finish(c, TRUE);
    D3D11_VIEWPORT next = {2, 0, 1, 1, 0, 1};
    c->lpVtbl->RSSetViewports(c, 1, &next);
    c->lpVtbl->Draw(c, 3, 0);
    ID3D11CommandList *second = finish(c, FALSE);
    EXPECT(first && second);
    clear(BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, first, FALSE);
    ctx->lpVtbl->ExecuteCommandList(ctx, second, FALSE);
    EXPECT_PIXELS(BLACK, GREEN, GREEN, BLACK);
    second->lpVtbl->Release(second);
    first->lpVtbl->Release(first);
    c->lpVtbl->Release(c);
    return 0;
}

/* An occlusion query and pipeline statistics around a list of four draws, which clears pixels 2
 * and 3 first. */
static int counted(ID3D11ShaderResourceView *blue) {
    ID3D11DeviceContext *c = deferred();
    EXPECT(c);
    prepare(c);
    const float red[4] = {1, 0, 0, 1};
    c->lpVtbl->ClearRenderTargetView(c, rtv, red);
    draw_pixel(c, 0, blue, white);
    draw_pixel(c, 1, blue, white);
    ID3D11CommandList *list = finish(c, FALSE);
    EXPECT(list);
    D3D11_QUERY_DESC occlusion_desc = {D3D11_QUERY_OCCLUSION, 0}, statistics_desc = {D3D11_QUERY_PIPELINE_STATISTICS, 0};
    ID3D11Query *occlusion = NULL, *statistics = NULL;
    EXPECT(d->lpVtbl->CreateQuery(d, &occlusion_desc, &occlusion) == S_OK);
    EXPECT(d->lpVtbl->CreateQuery(d, &statistics_desc, &statistics) == S_OK);
    clear(BLACK);
    ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)occlusion);
    ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)statistics);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, FALSE);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, FALSE);
    ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)statistics);
    ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)occlusion);
    UINT64 samples = 0;
    D3D11_QUERY_DATA_PIPELINE_STATISTICS counts;
    HRESULT status;
    while ((status = ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)occlusion, &samples, sizeof(samples), 0)) == S_FALSE) {}
    EXPECT(status == S_OK && samples == 4);
    while ((status = ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)statistics, &counts, sizeof(counts), 0)) == S_FALSE) {}
    EXPECT(status == S_OK && counts.IAVertices == 12 && counts.IAPrimitives == 4 && counts.VSInvocations == 12);
    EXPECT_PIXELS(BLUE, BLUE, RED, RED);
    statistics->lpVtbl->Release(statistics);
    occlusion->lpVtbl->Release(occlusion);
    list->lpVtbl->Release(list);
    c->lpVtbl->Release(c);
    return 0;
}

/* Two contexts recording at once, on threads of their own. */
typedef struct {
    ID3D11DeviceContext *context;
    ID3D11ShaderResourceView *view;
    unsigned first;
    ID3D11CommandList *list;
} Share;

static void *record_share(void *argument) {
    Share *share = argument;
    for (int round = 0; round < 64; ++round) {
        if (share->list) share->list->lpVtbl->Release(share->list);
        prepare(share->context);
        draw_pixel(share->context, share->first, share->view, white);
        draw_pixel(share->context, share->first + 1, share->view, white);
        share->list = finish(share->context, FALSE);
    }
    return NULL;
}

static int threads(ID3D11ShaderResourceView *green, ID3D11ShaderResourceView *blue) {
    Share shares[2] = {{deferred(), green, 0, NULL}, {deferred(), blue, 2, NULL}};
    EXPECT(shares[0].context && shares[1].context);
    pthread_t thread;
    EXPECT(pthread_create(&thread, NULL, record_share, &shares[1]) == 0);
    record_share(&shares[0]);
    EXPECT(pthread_join(thread, NULL) == 0);
    EXPECT(shares[0].list && shares[1].list);
    clear(BLACK);
    for (int i = 0; i < 2; ++i) {
        ctx->lpVtbl->ExecuteCommandList(ctx, shares[i].list, FALSE);
        shares[i].list->lpVtbl->Release(shares[i].list);
        shares[i].context->lpVtbl->Release(shares[i].context);
    }
    EXPECT_PIXELS(GREEN, GREEN, BLUE, BLUE);
    return 0;
}

static void write_buffer(ID3D11Buffer *buffer, float r, float g, float b, float a) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    const float value[4] = {r, g, b, a};
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) != S_OK) return;
    memcpy(mapped.pData, value, 16);
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)buffer, 0);
}

/* A stage reading b0 through b13. Both paths must notice b13 moving between slices of the same
 * upload buffer. The unbound registers read zero, b8 adds green, and b0 supplies alpha. */
static int all_constants(const char *directory, ID3D11ShaderResourceView *dark) {
    size_t size = 0;
    void *code = load(directory, "ps_all", &size);
    ID3D11PixelShader *all = NULL;
    EXPECT(code && d->lpVtbl->CreatePixelShader(d, code, size, NULL, &all) == S_OK);
    free(code);
    ID3D11DeviceContext *c = deferred();
    ID3D11Buffer *buffers[14] = {white};
    buffers[8] = tint(D3D11_USAGE_IMMUTABLE, 0, 1, 0, 0);
    buffers[13] = tint(D3D11_USAGE_DYNAMIC, 0, 0, 0, 0);
    EXPECT(c && buffers[8] && buffers[13]);
    prepare(c);
    c->lpVtbl->PSSetShader(c, all, NULL, 0);
    c->lpVtbl->PSSetConstantBuffers(c, 0, 14, buffers);
    draw_pixel(c, 2, dark, white);
    ID3D11CommandList *list = finish(c, FALSE);
    EXPECT(list);
    clear(BLACK);
    prepare(ctx);
    ctx->lpVtbl->PSSetShader(ctx, all, NULL, 0);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 14, buffers);
    draw_pixel(ctx, 0, dark, white);
    write_buffer(buffers[13], 1, 0, 0, 0);
    draw_pixel(ctx, 1, dark, white);
    write_buffer(buffers[13], 0, 0, 1, 0);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, FALSE);
    EXPECT_PIXELS(GREEN, RED | GREEN, BLUE | GREEN, BLACK);
    write_buffer(buffers[13], 1, 0, 1, 0);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, FALSE);
    EXPECT_PIXELS(GREEN, RED | GREEN, WHITE, BLACK);
    list->lpVtbl->Release(list);
    c->lpVtbl->Release(c);
    buffers[13]->lpVtbl->Release(buffers[13]);
    buffers[8]->lpVtbl->Release(buffers[8]);
    all->lpVtbl->Release(all);
    return 0;
}

/* Buffers that can change, which lists bind as they are when each executes. */
static int relocations(ID3D11ShaderResourceView *bright, ID3D11ShaderResourceView *dark) {
    ID3D11DeviceContext *c = deferred();
    EXPECT(c);
    /* Vertex and index buffers, degenerate when the list records, renamed with a triangle while the
     * immediate context's draw still reads them. */
    const float nothing[9] = {0}, triangle[9] = {-1, -1, 0, -1, 3, 0, 3, -1, 0};
    const unsigned short none[3] = {0, 0, 0}, all[3] = {0, 1, 2};
    D3D11_BUFFER_DESC vd = {sizeof(triangle), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_BUFFER_DESC id = {sizeof(all), D3D11_USAGE_DEFAULT, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA vinit = {nothing, 0, 0}, iinit = {none, 0, 0};
    ID3D11Buffer *late_vertices = NULL, *late_indices = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &vd, &vinit, &late_vertices) == S_OK);
    EXPECT(d->lpVtbl->CreateBuffer(d, &id, &iinit, &late_indices) == S_OK);
    UINT stride = 12, offset = 0;
    prepare(c);
    c->lpVtbl->IASetVertexBuffers(c, 0, 1, &late_vertices, &stride, &offset);
    c->lpVtbl->IASetIndexBuffer(c, late_indices, DXGI_FORMAT_R16_UINT, 0);
    D3D11_VIEWPORT first = {0, 0, 1, 1, 0, 1};
    c->lpVtbl->RSSetViewports(c, 1, &first);
    c->lpVtbl->PSSetShaderResources(c, 0, 1, &bright);
    c->lpVtbl->PSSetConstantBuffers(c, 0, 1, &white);
    c->lpVtbl->DrawIndexed(c, 3, 0, 0);
    ID3D11CommandList *geometry = finish(c, FALSE);
    EXPECT(geometry);
    clear(BLACK);
    prepare(ctx);
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &late_vertices, &stride, &offset);
    ctx->lpVtbl->IASetIndexBuffer(ctx, late_indices, DXGI_FORMAT_R16_UINT, 0);
    D3D11_VIEWPORT last = {3, 0, 1, 1, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &last);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &bright);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &white);
    ctx->lpVtbl->DrawIndexed(ctx, 3, 0, 0);
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)late_vertices, 0, NULL, triangle, 0, 0);
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)late_indices, 0, NULL, all, 0, 0);
    ctx->lpVtbl->ExecuteCommandList(ctx, geometry, FALSE);
    EXPECT_PIXELS(WHITE, BLACK, BLACK, BLACK);
    geometry->lpVtbl->Release(geometry);

    /* A dynamic constant buffer mapped before each of two lists in one submission, and again before
     * the first list executes once more. */
    ID3D11Buffer *dynamic = tint(D3D11_USAGE_DYNAMIC, 0, 0, 0, 1);
    EXPECT(dynamic);
    prepare(c);
    draw_pixel(c, 0, bright, dynamic);
    ID3D11CommandList *left = finish(c, FALSE);
    prepare(c);
    draw_pixel(c, 1, bright, dynamic);
    ID3D11CommandList *right = finish(c, FALSE);
    EXPECT(left && right);
    clear(BLACK);
    write_buffer(dynamic, 1, 0, 0, 1);
    ctx->lpVtbl->ExecuteCommandList(ctx, left, FALSE);
    write_buffer(dynamic, 0, 1, 0, 1);
    ctx->lpVtbl->ExecuteCommandList(ctx, right, FALSE);
    EXPECT_PIXELS(RED, GREEN, BLACK, BLACK);
    write_buffer(dynamic, 0, 0, 1, 1);
    ctx->lpVtbl->ExecuteCommandList(ctx, left, FALSE);
    EXPECT_PIXELS(BLUE, GREEN, BLACK, BLACK);
    right->lpVtbl->Release(right);
    left->lpVtbl->Release(left);

    /* Sets of constant buffers: eight (tint, then c1 to c7; c7's offset in a packet of its own), and
     * two. The dark texel tinted white is black; c1 and c7 (dynamic, mapped after the list records)
     * add red and blue, and c2 (immutable) green; the second set's c1 (dynamic) adds green. */
    ID3D11Buffer *buffers[8] = {white, tint(D3D11_USAGE_DYNAMIC, 0, 0, 0, 0), tint(D3D11_USAGE_IMMUTABLE, 0, 1, 0, 0), NULL, NULL, NULL,
                                NULL, tint(D3D11_USAGE_DYNAMIC, 0, 0, 0, 0)};
    ID3D11Buffer *zero = tint(D3D11_USAGE_IMMUTABLE, 0, 0, 0, 0), *second = tint(D3D11_USAGE_DYNAMIC, 0, 0, 0, 0);
    EXPECT(buffers[1] && buffers[2] && buffers[7] && zero && second);
    for (int i = 3; i < 7; ++i) buffers[i] = zero;
    prepare(c);
    c->lpVtbl->PSSetShader(c, ps_many, NULL, 0);
    c->lpVtbl->PSSetConstantBuffers(c, 0, 8, buffers);
    D3D11_VIEWPORT third = {2, 0, 1, 1, 0, 1};
    c->lpVtbl->RSSetViewports(c, 1, &third);
    c->lpVtbl->PSSetShaderResources(c, 0, 1, &dark);
    c->lpVtbl->Draw(c, 3, 0);
    c->lpVtbl->PSSetShader(c, ps_two, NULL, 0);
    c->lpVtbl->PSSetConstantBuffers(c, 1, 1, &second);
    c->lpVtbl->RSSetViewports(c, 1, &last);
    c->lpVtbl->Draw(c, 3, 0);
    ID3D11CommandList *sets = finish(c, FALSE);
    EXPECT(sets);
    clear(BLACK);
    /* A draw outside the target reads c1 and c7 first, so their maps rename them into new slices. */
    prepare(ctx);
    D3D11_VIEWPORT outside = {10, 0, 1, 1, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &outside);
    ctx->lpVtbl->PSSetShader(ctx, ps_many, NULL, 0);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 1, &dark);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 8, buffers);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    write_buffer(buffers[1], 1, 0, 0, 0);
    write_buffer(buffers[7], 0, 0, 1, 0);
    write_buffer(second, 0, 1, 0, 0);
    ctx->lpVtbl->ExecuteCommandList(ctx, sets, FALSE);
    EXPECT_PIXELS(BLACK, BLACK, WHITE, GREEN);
    sets->lpVtbl->Release(sets);
    for (int i = 1; i < 8; ++i)
        if (i < 3 || i == 7) buffers[i]->lpVtbl->Release(buffers[i]);
    second->lpVtbl->Release(second);
    zero->lpVtbl->Release(zero);
    dynamic->lpVtbl->Release(dynamic);
    late_indices->lpVtbl->Release(late_indices);
    late_vertices->lpVtbl->Release(late_vertices);
    c->lpVtbl->Release(c);
    return 0;
}

static int map_buffer(ID3D11DeviceContext *c, ID3D11Buffer *buffer, D3D11_MAP mode, float r, float g, float b, float a) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    const float value[4] = {r, g, b, a};
    EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)buffer, 0, mode, 0, &mapped) == S_OK);
    memcpy(mapped.pData, value, 16);
    c->lpVtbl->Unmap(c, (ID3D11Resource *)buffer, 0);
    return 0;
}

/* A 1x1 RGBA8 texture of `usage` (DEFAULT or DYNAMIC) holding `rgba`, and a view of it. */
static ID3D11Texture2D *own_texture(D3D11_USAGE usage, unsigned rgba, ID3D11ShaderResourceView **view) {
    D3D11_TEXTURE2D_DESC desc = {1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, usage, D3D11_BIND_SHADER_RESOURCE,
                                 usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : 0, 0};
    D3D11_SUBRESOURCE_DATA init = {&rgba, 4, 4};
    ID3D11Texture2D *texture = NULL;
    if (d->lpVtbl->CreateTexture2D(d, &desc, &init, &texture) != S_OK) return NULL;
    if (d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)texture, NULL, view) != S_OK) return NULL;
    return texture;
}

/* Calls executing at their place among a list's packets. */
static int events(ID3D11ShaderResourceView *bright, ID3D11ShaderResourceView *red) {
    ID3D11DeviceContext *c = deferred(), *other = deferred();
    ID3D11Buffer *dynamic = tint(D3D11_USAGE_DYNAMIC, 0, 0, 0, 1);
    EXPECT(c && other && dynamic);
    /* A constant buffer mapped before each draw of one pass. */
    prepare(c);
    const float colors[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}};
    for (unsigned i = 0; i < 4; ++i) {
        if (map_buffer(c, dynamic, D3D11_MAP_WRITE_DISCARD, colors[i][0], colors[i][1], colors[i][2], colors[i][3])) return 1;
        draw_pixel(c, i, bright, dynamic);
    }
    ID3D11CommandList *mapped = finish(c, FALSE);
    EXPECT(mapped);
    for (int round = 0; round < 2; ++round) {
        clear(BLACK);
        ctx->lpVtbl->ExecuteCommandList(ctx, mapped, FALSE);
        ctx->lpVtbl->ExecuteCommandList(ctx, mapped, FALSE);
        EXPECT_PIXELS(RED, GREEN, BLUE, WHITE);
    }
    /* After the list, the buffer holds what its last map wrote. */
    clear(BLACK);
    prepare(ctx);
    draw_pixel(ctx, 2, red, dynamic);
    EXPECT_PIXELS(BLACK, BLACK, RED, BLACK);
    mapped->lpVtbl->Release(mapped);

    /* A buffer and a texture updated, a texture copied and a dynamic texture mapped, each read by a
     * draw after it. */
    ID3D11ShaderResourceView *updated_view = NULL, *copied_view = NULL, *dynamic_view = NULL;
    ID3D11Texture2D *updated = own_texture(D3D11_USAGE_DEFAULT, BLACK, &updated_view);
    ID3D11Texture2D *copied = own_texture(D3D11_USAGE_DEFAULT, BLACK, &copied_view);
    ID3D11Texture2D *dynamic_texture = own_texture(D3D11_USAGE_DYNAMIC, BLACK, &dynamic_view);
    ID3D11Buffer *green = tint(D3D11_USAGE_DEFAULT, 0, 0, 0, 1);
    EXPECT(updated && copied && dynamic_texture && green);
    prepare(c);
    const float only_green[4] = {0, 1, 0, 1};
    c->lpVtbl->UpdateSubresource(c, (ID3D11Resource *)green, 0, NULL, only_green, 0, 0);
    draw_pixel(c, 0, bright, green);
    const unsigned blue = BLUE;
    c->lpVtbl->UpdateSubresource(c, (ID3D11Resource *)updated, 0, NULL, &blue, 4, 4);
    draw_pixel(c, 1, updated_view, white);
    c->lpVtbl->CopyResource(c, (ID3D11Resource *)copied, (ID3D11Resource *)updated);
    draw_pixel(c, 2, copied_view, white);
    D3D11_MAPPED_SUBRESOURCE texels;
    EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)dynamic_texture, 0, D3D11_MAP_WRITE_DISCARD, 0, &texels) == S_OK);
    *(unsigned *)texels.pData = RED;
    c->lpVtbl->Unmap(c, (ID3D11Resource *)dynamic_texture, 0);
    draw_pixel(c, 3, dynamic_view, white);
    ID3D11CommandList *transfers = finish(c, FALSE);
    EXPECT(transfers);
    clear(BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, transfers, FALSE);
    EXPECT_PIXELS(GREEN, BLUE, BLUE, RED);
    transfers->lpVtbl->Release(transfers);

    /* An occlusion query begun and ended in a list, around two draws. */
    D3D11_QUERY_DESC occlusion_desc = {D3D11_QUERY_OCCLUSION, 0};
    ID3D11Query *occlusion = NULL;
    EXPECT(d->lpVtbl->CreateQuery(d, &occlusion_desc, &occlusion) == S_OK);
    prepare(c);
    draw_pixel(c, 0, bright, white);
    c->lpVtbl->Begin(c, (ID3D11Asynchronous *)occlusion);
    draw_pixel(c, 1, bright, white);
    draw_pixel(c, 2, bright, white);
    c->lpVtbl->End(c, (ID3D11Asynchronous *)occlusion);
    draw_pixel(c, 3, bright, white);
    ID3D11CommandList *queried = finish(c, FALSE);
    EXPECT(queried);
    clear(BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, queried, FALSE);
    UINT64 samples = 0;
    HRESULT status;
    while ((status = ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)occlusion, &samples, sizeof(samples), 0)) == S_FALSE) {}
    EXPECT(status == S_OK && samples == 2);
    EXPECT_PIXELS(WHITE, WHITE, WHITE, WHITE);
    queried->lpVtbl->Release(queried);

    /* A list executed inside another context's list, between its draws. */
    prepare(other);
    draw_pixel(other, 1, red, white);
    ID3D11CommandList *inner = finish(other, FALSE);
    EXPECT(inner);
    prepare(c);
    draw_pixel(c, 0, bright, white);
    c->lpVtbl->ExecuteCommandList(c, inner, FALSE);
    prepare(c);
    draw_pixel(c, 2, bright, white);
    ID3D11CommandList *outer = finish(c, FALSE);
    EXPECT(outer);
    clear(BLACK);
    ctx->lpVtbl->ExecuteCommandList(ctx, outer, FALSE);
    EXPECT_PIXELS(WHITE, RED, WHITE, BLACK);
    outer->lpVtbl->Release(outer);
    inner->lpVtbl->Release(inner);

    occlusion->lpVtbl->Release(occlusion);
    green->lpVtbl->Release(green);
    dynamic_view->lpVtbl->Release(dynamic_view);
    dynamic_texture->lpVtbl->Release(dynamic_texture);
    copied_view->lpVtbl->Release(copied_view);
    copied->lpVtbl->Release(copied);
    updated_view->lpVtbl->Release(updated_view);
    updated->lpVtbl->Release(updated);
    dynamic->lpVtbl->Release(dynamic);
    other->lpVtbl->Release(other);
    c->lpVtbl->Release(c);
    return 0;
}

/* Lists alive at once, each reading four views no list read before: 1,200 tables, more than a
 * context's table cache holds (1,024), none of whose sets may be rewritten while its list lives;
 * then lists in turn, which may rewrite the sets of lists gone. */
static unsigned churn_color(int view) { return 0xff000000u | (unsigned)(view * 0x010203); }

static int churn(void) {
    enum { lists = 300 };
    ID3D11ShaderResourceView **views = calloc(4 * lists, sizeof(*views));
    ID3D11CommandList **recorded = calloc(lists, sizeof(*recorded));
    ID3D11DeviceContext *c = deferred();
    EXPECT(views && recorded && c);
    for (int i = 0; i < 4 * lists; ++i) EXPECT((views[i] = texel(churn_color(i))));
    for (int k = 0; k < lists; ++k) {
        prepare(c);
        for (unsigned i = 0; i < 4; ++i) draw_pixel(c, i, views[4 * k + i], white);
        EXPECT((recorded[k] = finish(c, FALSE)));
    }
    for (int k = 0; k < lists; ++k) {
        ctx->lpVtbl->ExecuteCommandList(ctx, recorded[k], FALSE);
        recorded[k]->lpVtbl->Release(recorded[k]);
        EXPECT_PIXELS(churn_color(4 * k), churn_color(4 * k + 1), churn_color(4 * k + 2), churn_color(4 * k + 3));
    }
    for (int k = 0; k < lists; ++k) {
        int first = 4 * ((k * 7) % lists);
        prepare(c);
        for (unsigned i = 0; i < 4; ++i) draw_pixel(c, i, views[first + 3 - i], white);
        ID3D11CommandList *list = finish(c, FALSE);
        EXPECT(list);
        ctx->lpVtbl->ExecuteCommandList(ctx, list, FALSE);
        list->lpVtbl->Release(list);
        if (k % 25 == 24) EXPECT_PIXELS(churn_color(first + 3), churn_color(first + 2), churn_color(first + 1), churn_color(first));
    }
    for (int i = 0; i < 4 * lists; ++i) views[i]->lpVtbl->Release(views[i]);
    free(recorded);
    free(views);
    c->lpVtbl->Release(c);
    return 0;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t vn = 0, pn = 0;
    void *vcode = load(directory, "vs_main", &vn), *pcode = load(directory, "ps_main", &pn);
    size_t mn = 0, tn = 0;
    void *mcode = load(directory, "ps_many", &mn), *tcode = load(directory, "ps_two", &tn);
    EXPECT(vcode && pcode && mcode && tcode);
    EXPECT(d->lpVtbl->CreatePixelShader(d, mcode, mn, NULL, &ps_many) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, tcode, tn, NULL, &ps_two) == S_OK);
    EXPECT(d->lpVtbl->CreateVertexShader(d, vcode, vn, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, pcode, pn, NULL, &ps) == S_OK);
    D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vcode, vn, &layout) == S_OK);
    const float triangle[9] = {-1, -1, 0, -1, 3, 0, 3, -1, 0};
    D3D11_BUFFER_DESC vd = {sizeof(triangle), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA vinit = {triangle, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &vd, &vinit, &vertices) == S_OK);
    EXPECT((white = tint(D3D11_USAGE_IMMUTABLE, 1, 1, 1, 1)));
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rd, &raster) == S_OK);
    D3D11_SAMPLER_DESC sd = {D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP,
                             D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, {0, 0, 0, 0}, 0, 3.402823466e+38f};
    EXPECT(d->lpVtbl->CreateSamplerState(d, &sd, &sampler) == S_OK);
    D3D11_TEXTURE2D_DESC td = {4, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target_texture) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging_texture) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target_texture, NULL, &rtv) == S_OK);

    ID3D11ShaderResourceView *red = texel(RED), *green = texel(GREEN), *blue = texel(BLUE), *bright = texel(WHITE), *dark = texel(BLACK);
    EXPECT(red && green && blue && bright && dark);
    if (static_list() || executed_again() || fallbacks(red, blue, bright) || states(red, green, bright) || counted(blue) ||
        threads(green, blue) || relocations(bright, dark) || all_constants(directory, dark) || events(bright, red) || churn())
        return 1;

    dark->lpVtbl->Release(dark);
    bright->lpVtbl->Release(bright);
    blue->lpVtbl->Release(blue);
    green->lpVtbl->Release(green);
    red->lpVtbl->Release(red);
    rtv->lpVtbl->Release(rtv);
    staging_texture->lpVtbl->Release(staging_texture);
    target_texture->lpVtbl->Release(target_texture);
    sampler->lpVtbl->Release(sampler);
    raster->lpVtbl->Release(raster);
    white->lpVtbl->Release(white);
    vertices->lpVtbl->Release(vertices);
    layout->lpVtbl->Release(layout);
    ps_two->lpVtbl->Release(ps_two);
    ps_many->lpVtbl->Release(ps_many);
    ps->lpVtbl->Release(ps);
    vs->lpVtbl->Release(vs);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    free(vcode);
    free(pcode);
    free(mcode);
    free(tcode);
    printf("lists: ok\n");
    return 0;
}
