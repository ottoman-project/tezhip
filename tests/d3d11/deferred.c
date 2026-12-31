/* D3D11 deferred contexts (src/d3d11/deferred.yugo), drawing with tests/d3d11/output.hlsl's
 * shaders on a 4x1 target:
 * - a deferred context's type, interfaces, and its own state, which its getters answer and
 *   FinishCommandList keeps or clears;
 * - command lists replayed by ExecuteCommandList from cleared state, the immediate context's own
 *   state restored or cleared after, and executed twice;
 * - deferred maps (WRITE_DISCARD then WRITE_NO_OVERWRITE, others refused) and updates, replayed;
 * - an occlusion query begun and ended on a deferred context, answered on the immediate one;
 * - a list executed inside another deferred context's list;
 * - deferred maps of a large buffer (large_maps), which write a version of the buffer itself: lists executed
 *   again give their own contents after the immediate context wrote the buffer in every way. */
#include <tezhip/d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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
    snprintf(path, sizeof(path), "%s/%s.dxbc", directory, name);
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
static ID3D11PixelShader *ps;
static ID3D11InputLayout *layout;
static ID3D11Buffer *vertices;
static ID3D11RasterizerState *raster;

/* Pixel 0 of the target, as RGBA8. */
static unsigned pixel(void) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging_texture, (ID3D11Resource *)target_texture);
    if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging_texture, 0, D3D11_MAP_READ, 0, &mapped) != S_OK) return 0xdeadbeef;
    unsigned value = ((const unsigned *)mapped.pData)[0];
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging_texture, 0);
    return value;
}

/* Everything a draw of the full target needs but its constant buffer, on context `c`. */
static void prepare(ID3D11DeviceContext *c) {
    UINT stride = 12, offset = 0;
    c->lpVtbl->IASetInputLayout(c, layout);
    c->lpVtbl->IASetVertexBuffers(c, 0, 1, &vertices, &stride, &offset);
    c->lpVtbl->IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->lpVtbl->VSSetShader(c, vs, NULL, 0);
    c->lpVtbl->PSSetShader(c, ps, NULL, 0);
    c->lpVtbl->RSSetState(c, raster);
    c->lpVtbl->OMSetRenderTargets(c, 1, &rtv, NULL);
    D3D11_VIEWPORT viewport = {0, 0, 4, 1, 0, 1};
    c->lpVtbl->RSSetViewports(c, 1, &viewport);
}

static ID3D11Buffer *color_buffer(D3D11_USAGE usage, float r, float g, float bl) {
    const float color[8] = {r, g, bl, 1, 0, 0, 0, 0};
    D3D11_BUFFER_DESC bd = {sizeof(color), usage, D3D11_BIND_CONSTANT_BUFFER, usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init = {color, 0, 0};
    ID3D11Buffer *b = NULL;
    return d->lpVtbl->CreateBuffer(d, &bd, &init, &b) == S_OK ? b : NULL;
}

/* Whether triangle `slot` of vertex buffer `b` covers the target now, drawn with green on black. */
static ID3D11Buffer *green_color;
static int covers(ID3D11Buffer *b, UINT slot) {
    UINT stride = 12, offset = 0;
    const float black[4] = {0, 0, 0, 1};
    prepare(ctx);
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &b, &stride, &offset);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &green_color);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
    ctx->lpVtbl->Draw(ctx, 3, slot * 3);
    return pixel() == 0xff00ff00;
}

enum { large_slots = 4096 }; /* 144 KiB */
static const float full[9] = {-1, -1, 0, -1, 3, 0, 3, -1, 0}, none[9];

/* A list whose WRITE_DISCARD map of `b` fills slot `slot` alone of the first eight, adding `more` by a
 * WRITE_NO_OVERWRITE map after a draw. */
static ID3D11CommandList *filling(ID3D11DeviceContext *c, ID3D11Buffer *b, UINT slot, UINT more) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    UINT stride = 12, offset = 0;
    ID3D11CommandList *made = NULL;
    prepare(c);
    c->lpVtbl->IASetVertexBuffers(c, 0, 1, &b, &stride, &offset);
    c->lpVtbl->PSSetConstantBuffers(c, 0, 1, &green_color);
    if (c->lpVtbl->Map(c, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) != S_OK) return NULL;
    float(*slots)[9] = mapped.pData;
    for (UINT k = 0; k < 8; ++k) memcpy(slots[k], k == slot ? full : none, sizeof(full));
    c->lpVtbl->Unmap(c, (ID3D11Resource *)b, 0);
    c->lpVtbl->Draw(c, 3, slot * 3);
    if (c->lpVtbl->Map(c, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped) != S_OK || mapped.pData != (void *)slots) return NULL;
    memcpy(slots[more], full, sizeof(full));
    c->lpVtbl->Unmap(c, (ID3D11Resource *)b, 0);
    c->lpVtbl->Draw(c, 3, more * 3);
    return c->lpVtbl->FinishCommandList(c, FALSE, &made) == S_OK ? made : NULL;
}

static int large_maps(ID3D11DeviceContext *deferred) {
    static float start[large_slots][9];
    memcpy(start[7], full, sizeof(full));
    D3D11_BUFFER_DESC bd = {sizeof(start), D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    D3D11_SUBRESOURCE_DATA init = {start, 0, 0};
    ID3D11Buffer *b = NULL;
    D3D11_MAPPED_SUBRESOURCE mapped;
    ID3D11CommandList *lists[12] = {0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &init, &b) == S_OK);
    /* Recording changes nothing; executing gives the list's contents, both maps'. */
    ID3D11CommandList *one = filling(deferred, b, 0, 2);
    EXPECT(one && covers(b, 7) && !covers(b, 0));
    ctx->lpVtbl->ExecuteCommandList(ctx, one, FALSE);
    EXPECT(pixel() == 0xff00ff00);
    EXPECT(covers(b, 0) && covers(b, 2) && !covers(b, 1) && !covers(b, 7));
    /* The immediate context adds to them, copies into them, and discards them; the list executed again each time
     * gives its own. */
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped) == S_OK);
    memcpy(((float(*)[9])mapped.pData)[1], full, sizeof(full));
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)b, 0);
    EXPECT(covers(b, 0) && covers(b, 1) && covers(b, 2) && !covers(b, 3));
    ctx->lpVtbl->ExecuteCommandList(ctx, one, FALSE);
    EXPECT(covers(b, 0) && !covers(b, 1) && covers(b, 2));
    D3D11_BOX box = {0, 0, 0, sizeof(full), 1, 1};
    ctx->lpVtbl->CopySubresourceRegion(ctx, (ID3D11Resource *)b, 0, 3 * sizeof(full), 0, 0, (ID3D11Resource *)vertices, 0, &box);
    EXPECT(covers(b, 0) && !covers(b, 1) && covers(b, 2) && covers(b, 3));
    ctx->lpVtbl->ExecuteCommandList(ctx, one, FALSE);
    EXPECT(covers(b, 0) && covers(b, 2) && !covers(b, 3));
    ctx->lpVtbl->Flush(ctx);
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
    for (UINT k = 0; k < 8; ++k) memcpy(((float(*)[9])mapped.pData)[k], k == 5 ? full : none, sizeof(full));
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)b, 0);
    EXPECT(covers(b, 5) && !covers(b, 0));
    ctx->lpVtbl->ExecuteCommandList(ctx, one, FALSE);
    EXPECT(covers(b, 0) && covers(b, 2) && !covers(b, 5));
    /* More lists alive than the buffer has versions, executed in turn and backwards. */
    for (UINT k = 0; k < 12; ++k) EXPECT((lists[k] = filling(deferred, b, k % 7, 7)) != NULL);
    EXPECT(covers(b, 0) && !covers(b, 7));
    for (UINT k = 0; k < 24; ++k) {
        const UINT at = k < 12 ? k : 23 - k;
        ctx->lpVtbl->ExecuteCommandList(ctx, lists[at], FALSE);
        EXPECT(covers(b, at % 7) && !covers(b, (at + 1) % 7) && covers(b, 7));
    }
    /* A list nested in one that maps the buffer before and after it. */
    prepare(deferred);
    EXPECT(deferred->lpVtbl->Map(deferred, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
    for (UINT k = 0; k < 8; ++k) memcpy(((float(*)[9])mapped.pData)[k], none, sizeof(full));
    deferred->lpVtbl->Unmap(deferred, (ID3D11Resource *)b, 0);
    deferred->lpVtbl->ExecuteCommandList(deferred, one, FALSE);
    EXPECT(deferred->lpVtbl->Map(deferred, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped) == S_OK);
    memcpy(((float(*)[9])mapped.pData)[6], full, sizeof(full));
    deferred->lpVtbl->Unmap(deferred, (ID3D11Resource *)b, 0);
    ID3D11CommandList *outer = NULL;
    EXPECT(deferred->lpVtbl->FinishCommandList(deferred, FALSE, &outer) == S_OK);
    ctx->lpVtbl->ExecuteCommandList(ctx, outer, FALSE);
    EXPECT(covers(b, 6) && !covers(b, 0) && !covers(b, 2));
    /* Contents outlive their list; a buffer released first lives as long as its lists. */
    ctx->lpVtbl->ExecuteCommandList(ctx, lists[3], FALSE);
    for (UINT k = 0; k < 12; ++k) lists[k]->lpVtbl->Release(lists[k]);
    EXPECT(covers(b, 3) && covers(b, 7));
    ctx->lpVtbl->ClearState(ctx);
    b->lpVtbl->Release(b);
    ctx->lpVtbl->ExecuteCommandList(ctx, one, FALSE);
    EXPECT(pixel() == 0xff00ff00);
    one->lpVtbl->Release(one);
    outer->lpVtbl->Release(outer);
    return 0;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t vs_size, ps_size;
    void *vs_code = load(directory, "output.vs_main", &vs_size), *ps_code = load(directory, "output.ps_color", &ps_size);
    EXPECT(vs_code && ps_code);
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);
    const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vs_code, vs_size, &layout) == S_OK);
    const float corners[9] = {-1, -1, 0, -1, 3, 0, 3, -1, 0};
    D3D11_BUFFER_DESC vd = {sizeof(corners), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA vinit = {corners, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &vd, &vinit, &vertices) == S_OK);
    D3D11_TEXTURE2D_DESC td = {4, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target_texture) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging_texture) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target_texture, NULL, &rtv) == S_OK);
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rd, &raster) == S_OK);
    ID3D11Buffer *red = color_buffer(D3D11_USAGE_IMMUTABLE, 1, 0, 0), *green = color_buffer(D3D11_USAGE_IMMUTABLE, 0, 1, 0),
                 *blue = color_buffer(D3D11_USAGE_IMMUTABLE, 0, 0, 1), *dynamic = color_buffer(D3D11_USAGE_DYNAMIC, 0, 0, 0),
                 *updated = color_buffer(D3D11_USAGE_DEFAULT, 0, 0, 0);
    EXPECT(red && green && blue && dynamic && updated);

    /* The deferred context: its type and interfaces. */
    ID3D11DeviceContext *deferred = NULL, *other = NULL;
    ID3D11DeviceContext1 *deferred1 = NULL;
    EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &deferred) == S_OK && deferred);
    EXPECT(deferred->lpVtbl->GetType(deferred) == D3D11_DEVICE_CONTEXT_DEFERRED);
    EXPECT(deferred->lpVtbl->QueryInterface(deferred, &IID_ID3D11DeviceContext1, (void **)&deferred1) == S_OK);
    deferred1->lpVtbl->Release(deferred1);
    ID3D11CommandList *list = NULL, *list2 = NULL;
    EXPECT(ctx->lpVtbl->FinishCommandList(ctx, FALSE, &list) == DXGI_ERROR_INVALID_CALL && !list);

    /* Its own state: getters answer it, FinishCommandList keeps it (TRUE) or clears it. */
    ID3D11Buffer *got = NULL;
    deferred->lpVtbl->PSGetConstantBuffers(deferred, 0, 1, &got);
    EXPECT(got == NULL);
    deferred->lpVtbl->PSSetConstantBuffers(deferred, 0, 1, &blue);
    deferred->lpVtbl->PSGetConstantBuffers(deferred, 0, 1, &got);
    EXPECT(got == blue);
    got->lpVtbl->Release(got);
    EXPECT(deferred->lpVtbl->FinishCommandList(deferred, TRUE, &list) == S_OK && list);
    deferred->lpVtbl->PSGetConstantBuffers(deferred, 0, 1, &got);
    EXPECT(got == blue);
    got->lpVtbl->Release(got);
    list->lpVtbl->Release(list);
    EXPECT(deferred->lpVtbl->FinishCommandList(deferred, FALSE, &list) == S_OK);
    deferred->lpVtbl->PSGetConstantBuffers(deferred, 0, 1, &got);
    EXPECT(got == NULL);
    list->lpVtbl->Release(list);

    /* A list drawing green. The immediate context's own constant buffer (red) is restored after
     * (TRUE), or cleared (FALSE); the list replays from cleared state, so it does not see red. */
    prepare(deferred);
    deferred->lpVtbl->PSSetConstantBuffers(deferred, 0, 1, &green);
    deferred->lpVtbl->Draw(deferred, 3, 0);
    EXPECT(deferred->lpVtbl->FinishCommandList(deferred, FALSE, &list) == S_OK);
    prepare(ctx);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &red);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    EXPECT(pixel() == 0xff0000ff);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, TRUE);
    EXPECT(pixel() == 0xff00ff00);
    ctx->lpVtbl->PSGetConstantBuffers(ctx, 0, 1, &got);
    EXPECT(got == red);
    got->lpVtbl->Release(got);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    EXPECT(pixel() == 0xff0000ff);
    /* Executed again, then clearing the immediate context's state. */
    ctx->lpVtbl->ExecuteCommandList(ctx, list, FALSE);
    EXPECT(pixel() == 0xff00ff00);
    ctx->lpVtbl->PSGetConstantBuffers(ctx, 0, 1, &got);
    EXPECT(got == NULL);

    /* Deferred maps: no NO_OVERWRITE before a discard, no reads or plain writes; a discard's
     * data replays, and a NO_OVERWRITE map continues it. */
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(deferred->lpVtbl->Map(deferred, (ID3D11Resource *)dynamic, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped) ==
           (HRESULT)0x887c0004);
    EXPECT(deferred->lpVtbl->Map(deferred, (ID3D11Resource *)dynamic, 0, D3D11_MAP_READ, 0, &mapped) == E_INVALIDARG);
    EXPECT(deferred->lpVtbl->Map(deferred, (ID3D11Resource *)dynamic, 0, D3D11_MAP_WRITE, 0, &mapped) == E_INVALIDARG);
    EXPECT(deferred->lpVtbl->Map(deferred, (ID3D11Resource *)dynamic, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK && mapped.pData);
    float *color = mapped.pData;
    color[0] = 0, color[1] = 0, color[2] = 1, color[3] = 1;
    deferred->lpVtbl->Unmap(deferred, (ID3D11Resource *)dynamic, 0);
    EXPECT(deferred->lpVtbl->Map(deferred, (ID3D11Resource *)dynamic, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &mapped) == S_OK &&
           mapped.pData == color && color[2] == 1);
    color[0] = 1;
    deferred->lpVtbl->Unmap(deferred, (ID3D11Resource *)dynamic, 0);
    prepare(deferred);
    deferred->lpVtbl->PSSetConstantBuffers(deferred, 0, 1, &dynamic);
    deferred->lpVtbl->Draw(deferred, 3, 0);
    /* And an update of a DEFAULT buffer, drawn after. */
    const float yellow[8] = {1, 1, 0, 1, 0, 0, 0, 0};
    deferred->lpVtbl->UpdateSubresource(deferred, (ID3D11Resource *)updated, 0, NULL, yellow, 0, 0);
    EXPECT(deferred->lpVtbl->FinishCommandList(deferred, FALSE, &list2) == S_OK);
    ctx->lpVtbl->ExecuteCommandList(ctx, list2, FALSE);
    EXPECT(pixel() == 0xffff00ff);
    prepare(ctx);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &updated);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    EXPECT(pixel() == 0xff00ffff);
    list2->lpVtbl->Release(list2);

    /* An occlusion query on the deferred context, answered after its list executes; GetData on a
     * deferred context is not its call. */
    D3D11_QUERY_DESC qd = {D3D11_QUERY_OCCLUSION, 0};
    ID3D11Query *query = NULL;
    UINT64 samples = 0;
    EXPECT(d->lpVtbl->CreateQuery(d, &qd, &query) == S_OK);
    prepare(deferred);
    deferred->lpVtbl->PSSetConstantBuffers(deferred, 0, 1, &red);
    deferred->lpVtbl->Begin(deferred, (ID3D11Asynchronous *)query);
    deferred->lpVtbl->Draw(deferred, 3, 0);
    deferred->lpVtbl->End(deferred, (ID3D11Asynchronous *)query);
    EXPECT(deferred->lpVtbl->GetData(deferred, (ID3D11Asynchronous *)query, NULL, 0, 0) == DXGI_ERROR_INVALID_CALL);
    EXPECT(deferred->lpVtbl->FinishCommandList(deferred, FALSE, &list2) == S_OK);
    EXPECT(ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)query, NULL, 0, 0) == DXGI_ERROR_INVALID_CALL);
    ctx->lpVtbl->ExecuteCommandList(ctx, list2, FALSE);
    HRESULT hr;
    /* Up to 10 seconds (a count of calls ran out under a parallel suite's load). */
    const time_t until = time(NULL) + 10;
    while ((hr = ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)query, &samples, sizeof(samples), 0)) == S_FALSE && time(NULL) < until) {}
    EXPECT(hr == S_OK && samples == 4);
    list2->lpVtbl->Release(list2);
    query->lpVtbl->Release(query);

    /* A list (drawing green) executed inside another deferred context's list, which then draws
     * blue with its state restored after the inner list. */
    EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &other) == S_OK);
    prepare(other);
    other->lpVtbl->PSSetConstantBuffers(other, 0, 1, &blue);
    other->lpVtbl->ExecuteCommandList(other, list, TRUE);
    other->lpVtbl->PSGetConstantBuffers(other, 0, 1, &got);
    EXPECT(got == blue);
    got->lpVtbl->Release(got);
    /* Recording draws nothing: the target is still the query's red. */
    EXPECT(pixel() == 0xff0000ff);
    other->lpVtbl->Draw(other, 3, 0);
    EXPECT(other->lpVtbl->FinishCommandList(other, FALSE, &list2) == S_OK);
    ctx->lpVtbl->ExecuteCommandList(ctx, list2, FALSE);
    EXPECT(pixel() == 0xffff0000);

    green_color = green;
    if (large_maps(deferred)) return 1;

    list2->lpVtbl->Release(list2);
    list->lpVtbl->Release(list);
    other->lpVtbl->Release(other);
    deferred->lpVtbl->Release(deferred);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    printf("deferred: ok\n");
    return 0;
}
