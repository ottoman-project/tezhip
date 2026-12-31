/* D3D11 timestamp queries as GPU times (src/d3d11/queries.yugo, target.TimestampRing), drawing with tests/d3d11/output.hlsl's
 * shaders, blended so that every draw is shaded:
 * - a disjoint query gives the rate and is not disjoint;
 * - 256 full-target draws take over twice what 2 take, and over a third of the time the CPU saw the whole take, which is
 *   no less than what the timestamps say (taken before the passes had finished, they said a hundredth);
 * - timestamps with nothing between them do not go back, nor do those of a command list, in and around it;
 * - a query ended again before it is read gives the last time; one left unread keeps its time while 5,000 others go round
 *   the ring of 4,096 within a submission and across them; one released unread is harmless.
 * With an argument after the directory: the CPU time a timestamp costs to record, and the GPU's between empty ones. */
#include <tezhip/d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#define EXPECT(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static void *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    static char bytes[2][65536];
    static int which;
    char *to = bytes[which++ & 1];
    *size = fread(to, 1, sizeof(bytes[0]), f);
    fclose(f);
    return to;
}
static ID3D11Asynchronous *make(D3D11_QUERY kind) {
    D3D11_QUERY_DESC desc = {kind, 0};
    ID3D11Query *q = NULL;
    return d->lpVtbl->CreateQuery(d, &desc, &q) == S_OK ? (ID3D11Asynchronous *)q : NULL;
}
static HRESULT result(ID3D11Asynchronous *q, void *data, UINT size) {
    HRESULT hr = S_FALSE;
    for (int i = 0; i < 100000 && hr == S_FALSE; i++) {
        hr = ctx->lpVtbl->GetData(ctx, q, data, size, 0);
        if (hr == S_FALSE) usleep(100);
    }
    return hr;
}
static UINT64 at(ID3D11Asynchronous *q) {
    UINT64 value = 0;
    return result(q, &value, sizeof(value)) == S_OK ? value : 0;
}
static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e9 + (double)t.tv_nsec;
}
static void state(ID3D11DeviceContext *c, ID3D11RenderTargetView *view, ID3D11Buffer *vertices, ID3D11InputLayout *layout,
    ID3D11VertexShader *vs, ID3D11PixelShader *ps, ID3D11Buffer *constants, ID3D11BlendState *blend) {
    const UINT stride = 12, zero = 0;
    const D3D11_VIEWPORT viewport = {0, 0, 2048, 2048, 0, 1};
    c->lpVtbl->OMSetRenderTargets(c, 1, &view, NULL);
    c->lpVtbl->OMSetBlendState(c, blend, NULL, ~0u);
    c->lpVtbl->RSSetViewports(c, 1, &viewport);
    c->lpVtbl->IASetInputLayout(c, layout);
    c->lpVtbl->IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->lpVtbl->IASetVertexBuffers(c, 0, 1, &vertices, &stride, &zero);
    c->lpVtbl->VSSetShader(c, vs, NULL, 0);
    c->lpVtbl->PSSetShader(c, ps, NULL, 0);
    c->lpVtbl->PSSetConstantBuffers(c, 0, 1, &constants);
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t vs_size, ps_size;
    void *vs_code = load(directory, "output.vs_main", &vs_size), *ps_code = load(directory, "output.ps_color", &ps_size);
    EXPECT(vs_code && ps_code);
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11InputLayout *layout;
    const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vs_code, vs_size, &layout) == S_OK);
    const float corners[9] = {-1, -1, 0, -1, 3, 0, 3, -1, 0}, colours[8] = {.01f, .01f, .01f, .5f};
    D3D11_BUFFER_DESC bd = {sizeof(corners), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA data = {corners, 0, 0};
    ID3D11Buffer *vertices, *constants;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &data, &vertices) == S_OK);
    bd.ByteWidth = sizeof(colours);
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    data.pSysMem = colours;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &data, &constants) == S_OK);
    const D3D11_TEXTURE2D_DESC td = {2048, 2048, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *texture;
    ID3D11RenderTargetView *view;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &texture) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)texture, NULL, &view) == S_OK);
    D3D11_BLEND_DESC blending = {0};
    blending.RenderTarget[0] = (D3D11_RENDER_TARGET_BLEND_DESC){1, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD,
        D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 15};
    ID3D11BlendState *blend;
    EXPECT(d->lpVtbl->CreateBlendState(d, &blending, &blend) == S_OK);
    state(ctx, view, vertices, layout, vs, ps, constants, blend);

    ID3D11Asynchronous *disjoint = make(D3D11_QUERY_TIMESTAMP_DISJOINT), *t[8], *unread = make(D3D11_QUERY_TIMESTAMP);
    EXPECT(disjoint && unread);
    for (int k = 0; k < 8; k++) EXPECT((t[k] = make(D3D11_QUERY_TIMESTAMP)));

    /* Work between timestamps; tried again when other work on the GPU got between. */
    UINT64 v[8];
    int good = 0;
    for (int attempt = 0; attempt < 10 && !good; attempt++) {
        const double start = now();
        ctx->lpVtbl->Begin(ctx, disjoint);
        ctx->lpVtbl->Draw(ctx, 3, 0);
        ctx->lpVtbl->End(ctx, t[0]);
        for (int k = 0; k < 2; k++) ctx->lpVtbl->Draw(ctx, 3, 0);
        ctx->lpVtbl->End(ctx, t[1]);
        for (int k = 0; k < 256; k++) ctx->lpVtbl->Draw(ctx, 3, 0);
        ctx->lpVtbl->End(ctx, t[2]);
        ctx->lpVtbl->End(ctx, t[3]);
        ctx->lpVtbl->End(ctx, disjoint);
        for (int k = 0; k < 4; k++) EXPECT((v[k] = at(t[k])) != 0 && (k == 0 || v[k] >= v[k - 1]));
        const double wall = now() - start;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {0, 7};
        EXPECT(result(disjoint, &dj, sizeof(dj)) == S_OK && dj.Frequency != 0 && !dj.Disjoint);
        const double tick = 1e9 / (double)dj.Frequency;
        EXPECT((double)(v[3] - v[0]) * tick <= wall);
        good = v[1] > v[0] && v[2] - v[1] > 2 * (v[1] - v[0]) && (double)(v[2] - v[1]) * tick > wall / 3;
        if (good) printf("2 draws %.0f us, 256 draws %.0f us, wall %.0f us\n", (double)(v[1] - v[0]) * tick / 1e3, (double)(v[2] - v[1]) * tick / 1e3, wall / 1e3);
    }
    if (!good) fprintf(stderr, "2 draws %llu, 256 draws %llu\n", (unsigned long long)(v[1] - v[0]), (unsigned long long)(v[2] - v[1]));
    EXPECT(good);

    /* A command list's, its pass interrupted, between the immediate context's. */
    ID3D11DeviceContext *deferred;
    ID3D11CommandList *list;
    EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &deferred) == S_OK);
    state(deferred, view, vertices, layout, vs, ps, constants, blend);
    deferred->lpVtbl->Draw(deferred, 3, 0);
    deferred->lpVtbl->End(deferred, t[1]);
    for (int k = 0; k < 8; k++) deferred->lpVtbl->Draw(deferred, 3, 0);
    deferred->lpVtbl->End(deferred, t[2]);
    deferred->lpVtbl->Draw(deferred, 3, 0);
    EXPECT(deferred->lpVtbl->FinishCommandList(deferred, 0, &list) == S_OK);
    ctx->lpVtbl->End(ctx, t[0]);
    ctx->lpVtbl->ExecuteCommandList(ctx, list, 1);
    ctx->lpVtbl->End(ctx, t[3]);
    for (int k = 0; k < 4; k++) EXPECT((v[k] = at(t[k])) != 0 && (k == 0 || v[k] > v[k - 1]));

    /* Ended again unread: the later time. */
    ctx->lpVtbl->End(ctx, t[0]);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, t[1]);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, t[0]);
    EXPECT((v[1] = at(t[1])) != 0 && at(t[0]) > v[1]);

    /* Round the ring: one unread, one released unread, then 5,000 others, some submitted as they go. */
    const float black[4] = {0};
    ctx->lpVtbl->End(ctx, t[0]);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, unread);
    ID3D11Asynchronous *dropped = make(D3D11_QUERY_TIMESTAMP);
    ctx->lpVtbl->End(ctx, dropped);
    dropped->lpVtbl->Release(dropped);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, t[1]);
    v[0] = at(t[0]);
    v[1] = at(t[1]);
    const D3D11_TEXTURE2D_DESC sd = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *small;
    ID3D11RenderTargetView *small_view;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &sd, NULL, &small) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)small, NULL, &small_view) == S_OK);
    const double start = now();
    for (int k = 0; k < 5000; k++) {
        ctx->lpVtbl->ClearRenderTargetView(ctx, small_view, black);
        ctx->lpVtbl->End(ctx, t[2 + k % 6]);
        if (k > 4500 && k % 100 == 0) ctx->lpVtbl->Flush(ctx);
    }
    const double recorded = now() - start;
    UINT64 last = 0;
    for (int k = 0; k < 6; k++) {
        const UINT64 value = at(t[2 + (5000 - 6 + k) % 6]);
        EXPECT(value > last);
        last = value;
    }
    const UINT64 kept = at(unread);
    EXPECT(v[0] != 0 && kept > v[0] && kept < v[1] && last > v[1]);
    if (argc > 2) printf("5,000 clears with timestamps: recorded %.1f ms, done %.1f ms\n", recorded / 1e6, (now() - start) / 1e6);

    list->lpVtbl->Release(list);
    deferred->lpVtbl->Release(deferred);
    /* One still unread as the context goes. */
    ctx->lpVtbl->End(ctx, unread);
    unread->lpVtbl->Release(unread);
    disjoint->lpVtbl->Release(disjoint);
    for (int k = 0; k < 8; k++) t[k]->lpVtbl->Release(t[k]);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    printf("timestamps: ok\n");
    return 0;
}
