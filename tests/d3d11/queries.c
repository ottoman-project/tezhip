/* D3D11 queries (src/d3d11/queries.yugo) on a 4x4 target, drawing with tests/d3d11/output.hlsl's
 * shaders and dispatching tests/d3d11/compute.hlsl's cs_read:
 * - creation: every query kind, which ones are predicates, their data sizes;
 * - GetData: unissued and building queries refuse, sizes must match;
 * - occlusion: overlapping queries, a query spanning pass breaks and begun outside a pass;
 * - predicates, SetPredication and GetPredication;
 * - pipeline statistics counted from draws and dispatches, the pixel shader's invocations as samples drawn;
 * - timestamps and TIMESTAMP_DISJOINT;
 * - counters: none;
 * - 9,000 queries inside one long one, wrapping the occlusion ring within a submission;
 * - on Metal, 100 full-target draws on 8192x8192 counting past 32 bits, each after an update of
 *   a constant buffer the pixel stage reads, so the GPU renders the pass in parts. */
#include <tezhip/d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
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

static ID3D11Asynchronous *make(D3D11_QUERY kind) {
    D3D11_QUERY_DESC desc = {kind, 0};
    ID3D11Query *q = NULL;
    return d->lpVtbl->CreateQuery(d, &desc, &q) == S_OK ? (ID3D11Asynchronous *)q : NULL;
}

/* GetData until the result is ready (for up to 10 s), flushing. */
static HRESULT result(ID3D11Asynchronous *q, void *data, UINT size) {
    HRESULT hr;
    for (int i = 0; i < 100000; i++) {
        if ((hr = ctx->lpVtbl->GetData(ctx, q, data, size, 0)) != S_FALSE) return hr;
        usleep(100);
    }
    return S_FALSE;
}

static UINT64 samples(ID3D11Asynchronous *q) {
    UINT64 value = ~(UINT64)0;
    return result(q, &value, sizeof(value)) == S_OK ? value : ~(UINT64)0;
}

static void viewport(float x, float y, float w, float h) {
    D3D11_VIEWPORT v = {x, y, w, h, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &v);
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);

    /* Creation: every kind; the predicates; their sizes. */
    static const UINT sizes[16] = {4, 8, 8, 16, 88, 4, 16, 4, 16, 4, 16, 4, 16, 4, 16, 4};
    for (UINT kind = 0; kind < 16; kind++) {
        D3D11_QUERY_DESC desc = {(D3D11_QUERY)kind, 0};
        ID3D11Query *q = NULL;
        EXPECT(d->lpVtbl->CreateQuery(d, &desc, NULL) == S_FALSE);
        EXPECT(d->lpVtbl->CreateQuery(d, &desc, &q) == S_OK && q);
        EXPECT(q->lpVtbl->GetDataSize(q) == sizes[kind]);
        D3D11_QUERY_DESC back;
        q->lpVtbl->GetDesc(q, &back);
        EXPECT(back.Query == desc.Query && back.MiscFlags == 0);
        BOOL predicate = kind == 5 || (kind >= 7 && (kind & 1));
        void *as = NULL;
        EXPECT((q->lpVtbl->QueryInterface(q, &IID_ID3D11Predicate, &as) == S_OK) == predicate);
        if (as) ((IUnknown *)as)->lpVtbl->Release((IUnknown *)as);
        q->lpVtbl->Release(q);
        ID3D11Predicate *p = NULL;
        BOOL creatable = kind == 5 || kind == 7;
        EXPECT(d->lpVtbl->CreatePredicate(d, &desc, NULL) == (creatable ? S_FALSE : E_INVALIDARG));
        EXPECT(d->lpVtbl->CreatePredicate(d, &desc, &p) == (creatable ? S_OK : E_INVALIDARG));
        if (p) p->lpVtbl->Release(p);
    }
    {
        ID3D11Query *q = (ID3D11Query *)1;
        D3D11_QUERY_DESC flags = {D3D11_QUERY_OCCLUSION, 2};
        EXPECT(d->lpVtbl->CreateQuery(d, NULL, &q) == E_INVALIDARG && !q);
        EXPECT(d->lpVtbl->CreateQuery(d, &flags, &q) == E_INVALIDARG);
    }

    /* Counters: none. */
    D3D11_COUNTER_INFO info;
    memset(&info, 0xff, sizeof(info));
    d->lpVtbl->CheckCounterInfo(d, &info);
    EXPECT(info.LastDeviceDependentCounter == 0 && info.NumSimultaneousCounters == 0);
    D3D11_COUNTER_DESC counter = {D3D11_COUNTER_DEVICE_DEPENDENT_0, 0};
    ID3D11Counter *made = NULL;
    EXPECT(d->lpVtbl->CreateCounter(d, &counter, &made) == DXGI_ERROR_UNSUPPORTED && !made);

    /* Drawing: a triangle covering the 4x4 target, or the viewport's part of it. */
    size_t vs_size, ps_size, cs_size;
    void *vs_code = load(directory, "output.vs_main", &vs_size), *ps_code = load(directory, "output.ps_color", &ps_size),
         *cs_code = load(directory, "compute.cs_read", &cs_size);
    EXPECT(vs_code && ps_code && cs_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11ComputeShader *cs = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);
    EXPECT(d->lpVtbl->CreateComputeShader(d, cs_code, cs_size, NULL, &cs) == S_OK);
    const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vs_code, vs_size, &layout) == S_OK);
    const float corners[9] = {-1, -1, 0, -1, 3, 0, 3, -1, 0};
    D3D11_BUFFER_DESC bd = {sizeof(corners), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init = {corners, 0, 0};
    ID3D11Buffer *vertices = NULL, *constants = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &init, &vertices) == S_OK);
    const float color[8] = {1, 0, 0, 1, 0, 0, 0, 0};
    D3D11_BUFFER_DESC cd = {sizeof(color), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA cinit = {color, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &cd, &cinit, &constants) == S_OK);
    D3D11_TEXTURE2D_DESC td = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *target = NULL, *copy = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    td.BindFlags = 0;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &copy) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    ID3D11RasterizerState *raster = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rd, &raster) == S_OK);
    UINT stride = 12, offset = 0;
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vertices, &stride, &offset);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &constants);
    ctx->lpVtbl->RSSetState(ctx, raster);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    viewport(0, 0, 4, 4);

    /* GetData: an unissued or building query refuses; sizes must match. */
    ID3D11Asynchronous *q = make(D3D11_QUERY_OCCLUSION);
    UINT64 value = 7;
    EXPECT(q);
    EXPECT(ctx->lpVtbl->GetData(ctx, q, NULL, 0, 0) == DXGI_ERROR_INVALID_CALL);
    ctx->lpVtbl->End(ctx, q);
    EXPECT(ctx->lpVtbl->GetData(ctx, q, &value, sizeof(value), 0) == DXGI_ERROR_INVALID_CALL && value == 7);
    ctx->lpVtbl->Begin(ctx, q);
    ctx->lpVtbl->Begin(ctx, q);
    EXPECT(ctx->lpVtbl->GetData(ctx, q, NULL, 0, 0) == DXGI_ERROR_INVALID_CALL);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, q);
    EXPECT(samples(q) == 16);
    EXPECT(ctx->lpVtbl->GetData(ctx, q, &value, 4, 0) == E_INVALIDARG);
    EXPECT(ctx->lpVtbl->GetData(ctx, q, NULL, 8, 0) == E_INVALIDARG);
    value = 7;
    EXPECT(ctx->lpVtbl->GetData(ctx, q, &value, 0, 0) == S_OK && value == 7);
    EXPECT(ctx->lpVtbl->GetData(ctx, q, &value, 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && value == 16);
    /* An End after the result: ignored. */
    ctx->lpVtbl->Begin(ctx, q);
    ctx->lpVtbl->End(ctx, q);
    ctx->lpVtbl->End(ctx, q);
    EXPECT(samples(q) == 0);

    /* Overlapping: a counts 16 + 4, b 4 + 16. */
    ID3D11Asynchronous *a = make(D3D11_QUERY_OCCLUSION), *b = make(D3D11_QUERY_OCCLUSION);
    EXPECT(a && b);
    ctx->lpVtbl->Begin(ctx, a);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->Begin(ctx, b);
    viewport(0, 0, 2, 2);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, a);
    viewport(0, 0, 4, 4);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, b);
    UINT64 sa = samples(a), sb = samples(b);
    if (sa != 20 || sb != 20) {
        fprintf(stderr, "overlapping: %llu and %llu samples, expected 20 and 20\n", (unsigned long long)sa, (unsigned long long)sb);
        return 1;
    }

    /* Begun outside a pass, across a pass break: 32. Copies outside the query count nothing. */
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)copy, (ID3D11Resource *)target);
    ctx->lpVtbl->Begin(ctx, a);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)copy, (ID3D11Resource *)target);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, a);
    EXPECT(samples(a) == 32);

    /* Predicates: one counting nothing is FALSE, one counting a draw TRUE. */
    ID3D11Asynchronous *p0 = make(D3D11_QUERY_OCCLUSION_PREDICATE), *p1 = make(D3D11_QUERY_OCCLUSION_PREDICATE);
    EXPECT(p0 && p1);
    ctx->lpVtbl->Begin(ctx, p0);
    ctx->lpVtbl->End(ctx, p0);
    ctx->lpVtbl->Begin(ctx, p1);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, p1);
    BOOL passed = 7;
    EXPECT(result(p0, &passed, sizeof(passed)) == S_OK && passed == FALSE);
    EXPECT(result(p1, &passed, sizeof(passed)) == S_OK && passed == TRUE);
    /* SetPredication holds its predicate; GetPredication returns it; ClearState unsets it. */
    ID3D11Predicate *set = (ID3D11Predicate *)p1, *got = NULL;
    BOOL when = 7;
    ctx->lpVtbl->SetPredication(ctx, set, TRUE);
    EXPECT(set->lpVtbl->Release(set) == 0);
    ctx->lpVtbl->GetPredication(ctx, &got, &when);
    EXPECT(got == set && when == TRUE);
    EXPECT(got->lpVtbl->Release(got) == 0);
    ctx->lpVtbl->SetPredication(ctx, (ID3D11Predicate *)q, FALSE);
    ctx->lpVtbl->GetPredication(ctx, &got, &when);
    EXPECT(got == set && when == TRUE);
    /* That reference keeps it once ClearState lets it go. */
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->GetPredication(ctx, &got, &when);
    EXPECT(got == NULL && when == FALSE);
    EXPECT(set->lpVtbl->Release(set) == 0);

    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vertices, &stride, &offset);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &constants);
    ctx->lpVtbl->RSSetState(ctx, raster);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    viewport(0, 0, 4, 4);

    /* Pipeline statistics: 3 + 2 x 3 vertices, 1 + 2 triangles; 2 groups of 8 threads. */
    ID3D11Asynchronous *s = make(D3D11_QUERY_PIPELINE_STATISTICS);
    EXPECT(s);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->Begin(ctx, s);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->DrawInstanced(ctx, 3, 2, 0, 0);
    ctx->lpVtbl->CSSetShader(ctx, cs, NULL, 0);
    ctx->lpVtbl->Dispatch(ctx, 2, 1, 1);
    ctx->lpVtbl->End(ctx, s);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    D3D11_QUERY_DATA_PIPELINE_STATISTICS stats;
    EXPECT(result(s, &stats, sizeof(stats)) == S_OK);
    /* The clipper passes the 3 triangles; the pixel shader runs for the samples they cover, some of the 4x4
     * viewport's for each of 3 draws. */
    if (stats.IAVertices != 9 || stats.IAPrimitives != 3 || stats.VSInvocations != 9 || stats.CInvocations != 3 ||
        stats.CPrimitives != 3 || stats.CSInvocations != 16 || stats.GSInvocations || stats.GSPrimitives || !stats.PSInvocations ||
        stats.PSInvocations > 3 * 16 || stats.HSInvocations || stats.DSInvocations) {
        fprintf(stderr, "statistics: IA %llu/%llu VS %llu C %llu/%llu PS %llu CS %llu\n", (unsigned long long)stats.IAVertices,
                (unsigned long long)stats.IAPrimitives, (unsigned long long)stats.VSInvocations,
                (unsigned long long)stats.CInvocations, (unsigned long long)stats.CPrimitives,
                (unsigned long long)stats.PSInvocations, (unsigned long long)stats.CSInvocations);
        return 1;
    }

    /* Timestamps: monotonic, inside a disjoint query that says they are not disjoint (timestamps.c checks what they measure). */
    ID3D11Asynchronous *disjoint = make(D3D11_QUERY_TIMESTAMP_DISJOINT), *t0 = make(D3D11_QUERY_TIMESTAMP),
                       *t1 = make(D3D11_QUERY_TIMESTAMP);
    EXPECT(disjoint && t0 && t1);
    ctx->lpVtbl->Begin(ctx, disjoint);
    ctx->lpVtbl->End(ctx, t0);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, t1);
    ctx->lpVtbl->End(ctx, disjoint);
    UINT64 first = 0, second = 0;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {0, 7};
    EXPECT(result(t0, &first, sizeof(first)) == S_OK && result(t1, &second, sizeof(second)) == S_OK && second >= first);
    EXPECT(result(disjoint, &dj, sizeof(dj)) == S_OK && dj.Frequency != 0 && dj.Disjoint == FALSE);

    /* The ring: one query spanning 9,000 others, each counting one sample, and one ended before
     * them whose result is read after. */
    ID3D11Asynchronous *early = make(D3D11_QUERY_OCCLUSION), *spanning = make(D3D11_QUERY_OCCLUSION), *each[32];
    EXPECT(early && spanning);
    for (int i = 0; i < 32; i++) EXPECT((each[i] = make(D3D11_QUERY_OCCLUSION)));
    ctx->lpVtbl->Begin(ctx, early);
    ctx->lpVtbl->Draw(ctx, 3, 0);
    ctx->lpVtbl->End(ctx, early);
    viewport(1, 1, 1, 1);
    ctx->lpVtbl->Begin(ctx, spanning);
    for (int i = 0; i < 9000; i++) {
        ctx->lpVtbl->Begin(ctx, each[i % 32]);
        ctx->lpVtbl->Draw(ctx, 3, 0);
        ctx->lpVtbl->End(ctx, each[i % 32]);
    }
    ctx->lpVtbl->End(ctx, spanning);
    UINT64 total = samples(spanning), before = samples(early);
    if (total != 9000 || before != 16) {
        fprintf(stderr, "ring: spanning %llu (expected 9000), early %llu (expected 16)\n", (unsigned long long)total,
                (unsigned long long)before);
        return 1;
    }
    for (int i = 0; i < 32; i++) EXPECT(samples(each[i]) == 1);

    /* Large counts, on Metal: host Vulkan's driver (MoltenVK) counts these itself. */
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    if (!route || strcmp(route, "vulkan") != 0) {
        D3D11_TEXTURE2D_DESC ld = {8192, 8192, 1, 1, DXGI_FORMAT_R8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        ID3D11Texture2D *large = NULL;
        ID3D11RenderTargetView *large_view = NULL;
        EXPECT(d->lpVtbl->CreateTexture2D(d, &ld, NULL, &large) == S_OK);
        EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)large, NULL, &large_view) == S_OK);
        D3D11_BUFFER_DESC ud = {sizeof(color), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        ID3D11Buffer *updated = NULL;
        EXPECT(d->lpVtbl->CreateBuffer(d, &ud, NULL, &updated) == S_OK);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &large_view, NULL);
        ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &updated);
        viewport(0, 0, 8192, 8192);
        ID3D11Asynchronous *large_query = make(D3D11_QUERY_OCCLUSION);
        EXPECT(large_query);
        ctx->lpVtbl->Begin(ctx, large_query);
        for (int i = 0; i < 100; i++) {
            ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)updated, 0, NULL, color, 0, 0);
            ctx->lpVtbl->Draw(ctx, 3, 0);
        }
        ctx->lpVtbl->End(ctx, large_query);
        UINT64 counted = samples(large_query);
        if (counted != 100ull * 8192 * 8192) {
            fprintf(stderr, "large: %llu samples, expected %llu\n", (unsigned long long)counted, 100ull * 8192 * 8192);
            return 1;
        }
        large_query->lpVtbl->Release(large_query);
        updated->lpVtbl->Release(updated);
        large_view->lpVtbl->Release(large_view);
        large->lpVtbl->Release(large);
    }

    for (int i = 0; i < 32; i++) each[i]->lpVtbl->Release(each[i]);
    ID3D11Asynchronous *all[] = {q, a, b, p0, s, disjoint, t0, t1, early, spanning};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) all[i]->lpVtbl->Release(all[i]);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    printf("queries: ok\n");
    return 0;
}
