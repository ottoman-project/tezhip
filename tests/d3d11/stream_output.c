/* Stream output (stream_output.hlsl): four points (position, value), captured with the
 * declaration (SV_Position 4 components, VALUE 4) to an SO buffer:
 * - through a geometry stage, three indexed draws whose index buffer offsets differ (0, 4 and 8 indices), the buffer
 *   bound at offset 0 then appended to: records in draw order;
 * - through a vertex shader's declaration (CreateGeometryShaderWithStreamOutput of vertex bytecode), the same;
 * - SOSetTargets at an offset writes from there, -1 appends to what the buffer holds;
 * - DrawAuto draws what stream output wrote to the buffer at input slot 0, from its offset;
 * - SO_STATISTICS and SO_OVERFLOW_PREDICATE count what was written and needed, overflowing a small buffer, begun
 *   mid-pass and before the declared shader is bound, overlapping (one open about 40 others, past a chunk), and across a
 *   Flush;
 * - indirect draws capture as direct ones do, and draw without targets bound (no session) losing nothing.
 * - a pipeline changed between two draws of a session keeps the records in order;
 * - a slot declared and not bound drops what it is given, the other slot's records written (host Vulkan);
 * - a declaration rasterizing stream 0 captures and draws, and an empty scissor stops the drawing alone;
 * - DrawAuto from past what stream output wrote draws nothing.
 * MoltenVK has no stream output (E_NOTIMPL at creation). */
#if defined(__linux__) || defined(HOST_LINUX)
#define METAL_DEFAULT 0
#else
#define METAL_DEFAULT 1
#endif
#include <tezhip/d3d11.h>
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

static const char *directory;
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/stream_output.%s.dxbc", directory, name);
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

static const float points[4][8] = {
    {-1, -1, 0, 1, 1, 0, 0, 0}, {-1, 1, 0, 1, 2, 0, 0, 0}, {1, -1, 0, 1, 3, 0, 0, 0}, {1, 1, 0, 1, 4, 0, 0, 0}};
static const unsigned indices[12] = {0, 1, 2, 3, 3, 2, 1, 0, 1, 3, 2, 0};

/* Reads `count` 8-float records of `buffer` from record `first` and checks them against points[order[i]]. */
static int check_records(ID3D11Buffer *buffer, unsigned first, unsigned count, const unsigned *order, const char *what) {
    D3D11_BUFFER_DESC bd = {.ByteWidth = 1024, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ID3D11Buffer *staging = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &staging) == S_OK);
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)buffer);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    const float *records = (const float *)mapped.pData;
    int status = 0;
    for (unsigned i = 0; i < count && !status; i++)
        if (memcmp(records + 8 * (first + i), points[order[i]], sizeof(points[0]))) {
            const float *r = records + 8 * (first + i);
            fprintf(stderr, "%s: record %u is (%g %g %g %g | %g), expected point %u\n", what, first + i, r[0], r[1], r[2], r[3], r[4], order[i]);
            status = 1;
        }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    staging->lpVtbl->Release(staging);
    return status;
}

static ID3D11Buffer *so_buffer(void) {
    D3D11_BUFFER_DESC bd = {.ByteWidth = 1024, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_STREAM_OUTPUT};
    ID3D11Buffer *b = NULL;
    return d->lpVtbl->CreateBuffer(d, &bd, NULL, &b) == S_OK ? b : NULL;
}

int main(int argc, char **argv) {
    directory = argc > 1 ? argv[1] : "tests/d3d11";
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    const int metal = route ? strcmp(route, "vulkan") != 0 : METAL_DEFAULT;
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t vs_size = 0, gs_size = 0;
    void *vs_code = load("vs_main", &vs_size), *gs_code = load("gs_main", &gs_size);
    EXPECT(vs_code && gs_code);
    const D3D11_SO_DECLARATION_ENTRY declaration[2] = {{0, "SV_Position", 0, 0, 4, 0}, {0, "VALUE", 0, 0, 4, 0}};
    UINT stride = 32;
    ID3D11GeometryShader *gs = NULL, *vs_so = NULL;
    HRESULT hr = d->lpVtbl->CreateGeometryShaderWithStreamOutput(d, gs_code, gs_size, declaration, 2, &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, NULL, &gs);
    /* MoltenVK's; Linux's drivers capture. */
    if (!metal && METAL_DEFAULT) {
        EXPECT(hr == E_NOTIMPL && !gs);
        printf("stream_output: host Vulkan has none\n");
        return 0;
    }
    EXPECT(hr == S_OK);
    EXPECT(d->lpVtbl->CreateGeometryShaderWithStreamOutput(d, vs_code, vs_size, declaration, 2, &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, NULL,
                                                           &vs_so) == S_OK);
    ID3D11VertexShader *vs = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    const D3D11_INPUT_ELEMENT_DESC elements[2] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                                  {"VALUE", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, elements, 2, vs_code, vs_size, &layout) == S_OK);
    D3D11_BUFFER_DESC bd = {.ByteWidth = sizeof(points), .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_VERTEX_BUFFER};
    D3D11_SUBRESOURCE_DATA vdata = {points, 0, 0};
    ID3D11Buffer *vb = NULL, *ib = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &vdata, &vb) == S_OK);
    bd.ByteWidth = sizeof(indices);
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA idata = {indices, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &idata, &ib) == S_OK);
    D3D11_VIEWPORT viewport = {0, 0, 4, 4, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    const UINT vstride = 32, zero = 0;
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &vstride, &zero);
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    const unsigned order[12] = {0, 1, 2, 3, 3, 2, 1, 0, 1, 3, 2, 0};

    ID3D11GeometryShader *stages[2] = {gs, vs_so};
    const char *names[2] = {"geometry stage", "vertex shader's declaration"};
    for (int s = 0; s < 2; s++) {
        ID3D11Buffer *so = so_buffer();
        EXPECT(so);
        ctx->lpVtbl->GSSetShader(ctx, stages[s], NULL, 0);
        ctx->lpVtbl->SOSetTargets(ctx, 1, &so, &zero);
        for (unsigned k = 0; k < 3; k++) {
            ctx->lpVtbl->IASetIndexBuffer(ctx, ib, DXGI_FORMAT_R32_UINT, 16 * k);
            ctx->lpVtbl->DrawIndexed(ctx, 4, 0, 0);
        }
        if (check_records(so, 0, 12, order, names[s])) return 1;
        /* At an offset of 2 records, then appended to with -1. */
        const UINT at = 64, append = ~0u;
        ctx->lpVtbl->SOSetTargets(ctx, 1, &so, &at);
        ctx->lpVtbl->IASetIndexBuffer(ctx, ib, DXGI_FORMAT_R32_UINT, 0);
        ctx->lpVtbl->DrawIndexed(ctx, 4, 0, 0);
        ctx->lpVtbl->SOSetTargets(ctx, 1, &so, &append);
        ctx->lpVtbl->IASetIndexBuffer(ctx, ib, DXGI_FORMAT_R32_UINT, 16);
        ctx->lpVtbl->DrawIndexed(ctx, 4, 0, 0);
        const unsigned resumed[8] = {0, 1, 2, 3, 3, 2, 1, 0};
        if (check_records(so, 2, 8, resumed, names[s])) return 1;
        ID3D11Buffer *none = NULL;
        ctx->lpVtbl->SOSetTargets(ctx, 1, &none, &zero);
        so->lpVtbl->Release(so);
    }

    /* DrawAuto: the four points captured into a buffer bound then at input slot 0 (offsets 0 and 32), drawn into a second
     * capture through the vertex shader's declaration: 4 records, then the last 3. */
    {
        D3D11_BUFFER_DESC ad = {.ByteWidth = 1024, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_VERTEX_BUFFER};
        ID3D11Buffer *captured = NULL, *second = so_buffer();
        EXPECT(second && d->lpVtbl->CreateBuffer(d, &ad, NULL, &captured) == S_OK);
        ctx->lpVtbl->GSSetShader(ctx, vs_so, NULL, 0);
        ctx->lpVtbl->SOSetTargets(ctx, 1, &captured, &zero);
        ctx->lpVtbl->Draw(ctx, 4, 0);
        ID3D11Buffer *none = NULL;
        ctx->lpVtbl->SOSetTargets(ctx, 1, &none, &zero);
        const unsigned plain[4] = {0, 1, 2, 3};
        for (UINT at = 0; at <= 32; at += 32) {
            ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &captured, &vstride, &at);
            ctx->lpVtbl->SOSetTargets(ctx, 1, &second, &zero);
            ctx->lpVtbl->DrawAuto(ctx);
            ctx->lpVtbl->SOSetTargets(ctx, 1, &none, &zero);
            if (check_records(second, 0, at ? 3 : 4, plain + at / 32, at ? "DrawAuto at 32" : "DrawAuto")) return 1;
        }
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &vstride, &zero);
        captured->lpVtbl->Release(captured);
        second->lpVtbl->Release(second);
    }

    /* Statistics and overflow: SO_STATISTICS and SO_OVERFLOW_PREDICATE around four points streamed by the vertex shader's
     * declaration, into a buffer with room (4 written of 4) and one of two records (2 of 4, overflowing); begun between
     * two draws of one pass (the second's counted); and begun before the declared shader is bound (counted by the
     * captures). */
    {
        D3D11_QUERY_DESC qd = {D3D11_QUERY_SO_STATISTICS, 0}, pd = {D3D11_QUERY_SO_OVERFLOW_PREDICATE, 0};
        ID3D11Query *statistics = NULL, *overflow = NULL;
        EXPECT(d->lpVtbl->CreateQuery(d, &qd, &statistics) == S_OK && d->lpVtbl->CreateQuery(d, &pd, &overflow) == S_OK);
        D3D11_BUFFER_DESC small = {.ByteWidth = 64, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_STREAM_OUTPUT};
        ID3D11Buffer *room = so_buffer(), *tight = NULL, *none = NULL;
        EXPECT(room && d->lpVtbl->CreateBuffer(d, &small, NULL, &tight) == S_OK);
        struct { ID3D11Buffer *target; int before; int bind_after; UINT64 written, needed; BOOL overflows; const char *what; } cases[4] = {
            {room, 0, 0, 4, 4, 0, "room"},
            {tight, 0, 0, 2, 4, 1, "two records"},
            {room, 1, 0, 4, 4, 0, "begun mid-pass"},
            {room, 0, 1, 4, 4, 0, "shader bound after Begin"},
        };
        for (int c = 0; c < 4; c++) {
            ctx->lpVtbl->GSSetShader(ctx, cases[c].bind_after ? NULL : vs_so, NULL, 0);
            ctx->lpVtbl->SOSetTargets(ctx, 1, &cases[c].target, &zero);
            if (cases[c].before) ctx->lpVtbl->Draw(ctx, 4, 0);
            ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)statistics);
            ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)overflow);
            if (cases[c].bind_after) ctx->lpVtbl->GSSetShader(ctx, vs_so, NULL, 0);
            ctx->lpVtbl->Draw(ctx, 4, 0);
            ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)statistics);
            ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)overflow);
            D3D11_QUERY_DATA_SO_STATISTICS got = {0};
            BOOL overflowed = 2;
            while (ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)statistics, &got, sizeof(got), 0) == S_FALSE) {}
            while (ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)overflow, &overflowed, sizeof(overflowed), 0) == S_FALSE) {}
            if (got.NumPrimitivesWritten != cases[c].written || got.PrimitivesStorageNeeded != cases[c].needed || overflowed != cases[c].overflows) {
                fprintf(stderr, "statistics, %s: written %llu needed %llu overflow %d, expected %llu %llu %d\n", cases[c].what,
                        (unsigned long long)got.NumPrimitivesWritten, (unsigned long long)got.PrimitivesStorageNeeded, overflowed,
                        (unsigned long long)cases[c].written, (unsigned long long)cases[c].needed, cases[c].overflows);
                return 1;
            }
            ctx->lpVtbl->SOSetTargets(ctx, 1, &none, &zero);
        }
        /* Overlapping: SO_STATISTICS open around 40 STREAM0 queries begun and ended about a draw each (81 segments, past a
         * chunk of 64): 160 written, 4 each. */
        D3D11_QUERY_DESC sd = {D3D11_QUERY_SO_STATISTICS_STREAM0, 0};
        ID3D11Query *inner = NULL;
        EXPECT(d->lpVtbl->CreateQuery(d, &sd, &inner) == S_OK);
        ctx->lpVtbl->GSSetShader(ctx, vs_so, NULL, 0);
        ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)statistics);
        for (int k = 0; k < 40; k++) {
            ID3D11Buffer *fresh = so_buffer();
            ctx->lpVtbl->SOSetTargets(ctx, 1, &fresh, &zero);
            ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)inner);
            ctx->lpVtbl->Draw(ctx, 4, 0);
            ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)inner);
            D3D11_QUERY_DATA_SO_STATISTICS got = {0};
            while (ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)inner, &got, sizeof(got), 0) == S_FALSE) {}
            if (got.NumPrimitivesWritten != 4 || got.PrimitivesStorageNeeded != 4) {
                fprintf(stderr, "statistics, inner %d: written %llu needed %llu\n", k, (unsigned long long)got.NumPrimitivesWritten,
                        (unsigned long long)got.PrimitivesStorageNeeded);
                return 1;
            }
            ctx->lpVtbl->SOSetTargets(ctx, 1, &none, &zero);
            fresh->lpVtbl->Release(fresh);
        }
        ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)statistics);
        D3D11_QUERY_DATA_SO_STATISTICS outer = {0};
        while (ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)statistics, &outer, sizeof(outer), 0) == S_FALSE) {}
        if (outer.NumPrimitivesWritten != 160 || outer.PrimitivesStorageNeeded != 160) {
            fprintf(stderr, "statistics, outer: written %llu needed %llu\n", (unsigned long long)outer.NumPrimitivesWritten,
                    (unsigned long long)outer.PrimitivesStorageNeeded);
            return 1;
        }
        /* Spanning submissions: Begin, a draw, Flush, a draw, End (main's stream queries count within one): 8 written. */
        {
            ID3D11Buffer *fresh = so_buffer();
            ctx->lpVtbl->SOSetTargets(ctx, 1, &fresh, &zero);
            ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)statistics);
            ctx->lpVtbl->Draw(ctx, 4, 0);
            ctx->lpVtbl->Flush(ctx);
            ctx->lpVtbl->Draw(ctx, 4, 0);
            ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)statistics);
            D3D11_QUERY_DATA_SO_STATISTICS spanning = {0};
            while (ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)statistics, &spanning, sizeof(spanning), 0) == S_FALSE) {}
            if (spanning.NumPrimitivesWritten != 8 || spanning.PrimitivesStorageNeeded != 8) {
                fprintf(stderr, "statistics, across a Flush: written %llu needed %llu\n", (unsigned long long)spanning.NumPrimitivesWritten,
                        (unsigned long long)spanning.PrimitivesStorageNeeded);
                return 1;
            }
            ctx->lpVtbl->SOSetTargets(ctx, 1, &none, &zero);
            fresh->lpVtbl->Release(fresh);
        }
        inner->lpVtbl->Release(inner);
        room->lpVtbl->Release(room);
        tight->lpVtbl->Release(tight);
        statistics->lpVtbl->Release(statistics);
        overflow->lpVtbl->Release(overflow);
    }

    /* Indirect draws: captured with targets bound, and drawn without (no session) with nothing lost. */
    {
        const UINT args[5] = {4, 1, 0, 0, 0};
        D3D11_BUFFER_DESC ad = {.ByteWidth = sizeof(args), .Usage = D3D11_USAGE_DEFAULT, .MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS};
        D3D11_SUBRESOURCE_DATA adata = {args, 0, 0};
        ID3D11Buffer *indirect = NULL, *so = so_buffer();
        EXPECT(so && d->lpVtbl->CreateBuffer(d, &ad, &adata, &indirect) == S_OK);
        ctx->lpVtbl->GSSetShader(ctx, gs, NULL, 0);
        ctx->lpVtbl->SOSetTargets(ctx, 1, &so, &zero);
        ctx->lpVtbl->IASetIndexBuffer(ctx, ib, DXGI_FORMAT_R32_UINT, 16);
        ctx->lpVtbl->DrawIndexedInstancedIndirect(ctx, indirect, 0);
        const unsigned reversed[4] = {3, 2, 1, 0};
        if (check_records(so, 0, 4, reversed, "indirect")) return 1;
        ID3D11Buffer *none = NULL;
        ctx->lpVtbl->SOSetTargets(ctx, 1, &none, &zero);
        ctx->lpVtbl->DrawIndexedInstancedIndirect(ctx, indirect, 0);
        ctx->lpVtbl->DrawIndexed(ctx, 4, 0, 0);
        if (check_records(so, 0, 4, reversed, "indirect, no targets")) return 1;
        indirect->lpVtbl->Release(indirect);
        so->lpVtbl->Release(so);
    }

    /* A pipeline changed within a session: the vertex stride doubled between two draws, the records in draw order. */
    for (int s = 0; s < 2; s++) {
        ID3D11Buffer *so = so_buffer(), *none = NULL;
        const UINT wide = 64;
        EXPECT(so);
        ctx->lpVtbl->GSSetShader(ctx, stages[s], NULL, 0);
        ctx->lpVtbl->SOSetTargets(ctx, 1, &so, &zero);
        ctx->lpVtbl->Draw(ctx, 4, 0);
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &wide, &zero);
        ctx->lpVtbl->Draw(ctx, 2, 0);
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &vstride, &zero);
        ctx->lpVtbl->Draw(ctx, 1, 3);
        const unsigned changed[7] = {0, 1, 2, 3, 0, 2, 3};
        if (check_records(so, 0, 7, changed, "pipeline changed")) return 1;
        ctx->lpVtbl->SOSetTargets(ctx, 1, &none, &zero);
        so->lpVtbl->Release(so);
    }

    /* The position to slot 0 and the value to slot 1, slot 1 alone bound: its values written. Not on Metal yet, whose
     * capture kernels take a missing target for a full one. */
    for (int s = metal ? 2 : 0; s < 2; s++) {
        const D3D11_SO_DECLARATION_ENTRY split[2] = {{0, "SV_Position", 0, 0, 4, 0}, {0, "VALUE", 0, 0, 4, 1}};
        const UINT strides[2] = {16, 16}, zeros[2] = {0, 0};
        ID3D11GeometryShader *two = NULL;
        ID3D11Buffer *targets[2] = {NULL, so_buffer()}, *none[2] = {NULL, NULL}, *staging = NULL;
        EXPECT(targets[1] && d->lpVtbl->CreateGeometryShaderWithStreamOutput(d, s ? vs_code : gs_code, s ? vs_size : gs_size, split, 2, strides, 2,
                                                                             D3D11_SO_NO_RASTERIZED_STREAM, NULL, &two) == S_OK);
        ctx->lpVtbl->GSSetShader(ctx, two, NULL, 0);
        ctx->lpVtbl->SOSetTargets(ctx, 2, targets, zeros);
        ctx->lpVtbl->Draw(ctx, 4, 0);
        ctx->lpVtbl->SOSetTargets(ctx, 2, none, zeros);
        D3D11_BUFFER_DESC sd = {.ByteWidth = 1024, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(d->lpVtbl->CreateBuffer(d, &sd, NULL, &staging) == S_OK);
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)targets[1]);
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        for (int k = 0; k < 4; k++) {
            const float *r = (const float *)mapped.pData + 4 * k;
            if (memcmp(r, points[k] + 4, 16)) {
                fprintf(stderr, "slot 1 alone, %s: record %d is (%g %g %g %g)\n", names[s], k, r[0], r[1], r[2], r[3]);
                return 1;
            }
        }
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
        staging->lpVtbl->Release(staging);
        targets[1]->lpVtbl->Release(targets[1]);
        two->lpVtbl->Release(two);
    }

    /* Rasterizing stream 0: a point captured and drawn; then with an empty scissor, captured alone. */
    for (int s = 0; s < 2; s++) {
        size_t ps_size = 0;
        void *ps_code = load("ps_main", &ps_size);
        const float inside[8] = {0.25f, 0.25f, 0, 1, 1, 0.5f, 0.25f, 1}, black[4] = {0, 0, 0, 0};
        ID3D11PixelShader *ps = NULL;
        ID3D11GeometryShader *drawn = NULL;
        ID3D11Texture2D *color = NULL, *read = NULL;
        ID3D11RenderTargetView *rtv = NULL, *no_view = NULL;
        ID3D11RasterizerState *cut = NULL;
        ID3D11Buffer *one = NULL, *none = NULL;
        EXPECT(ps_code && d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);
        free(ps_code);
        EXPECT(d->lpVtbl->CreateGeometryShaderWithStreamOutput(d, s ? vs_code : gs_code, s ? vs_size : gs_size, declaration, 2, &stride, 1, 0, NULL, &drawn) == S_OK);
        D3D11_BUFFER_DESC od = {.ByteWidth = sizeof(inside), .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_VERTEX_BUFFER};
        D3D11_SUBRESOURCE_DATA odata = {inside, 0, 0};
        EXPECT(d->lpVtbl->CreateBuffer(d, &od, &odata, &one) == S_OK);
        D3D11_TEXTURE2D_DESC td = {.Width = 4, .Height = 4, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {1, 0},
                                   .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &color) == S_OK);
        EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)color, NULL, &rtv) == S_OK);
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &read) == S_OK);
        D3D11_RASTERIZER_DESC rd = {.FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_NONE, .DepthClipEnable = 1, .ScissorEnable = 1};
        EXPECT(d->lpVtbl->CreateRasterizerState(d, &rd, &cut) == S_OK);
        const D3D11_RECT empty = {0, 0, 0, 0};
        ctx->lpVtbl->RSSetScissorRects(ctx, 1, &empty);
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &one, &vstride, &zero);
        ctx->lpVtbl->GSSetShader(ctx, drawn, NULL, 0);
        ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
        for (int scissored = 0; scissored < 2; scissored++) {
            ID3D11Buffer *so = so_buffer(), *staging = NULL;
            D3D11_MAPPED_SUBRESOURCE mapped;
            EXPECT(so);
            ctx->lpVtbl->RSSetState(ctx, scissored ? cut : NULL);
            ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
            ctx->lpVtbl->SOSetTargets(ctx, 1, &so, &zero);
            ctx->lpVtbl->Draw(ctx, 1, 0);
            ctx->lpVtbl->SOSetTargets(ctx, 1, &none, &zero);
            D3D11_BUFFER_DESC sd = {.ByteWidth = 1024, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
            EXPECT(d->lpVtbl->CreateBuffer(d, &sd, NULL, &staging) == S_OK);
            ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)so);
            ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)read, (ID3D11Resource *)color);
            EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
            if (memcmp(mapped.pData, inside, sizeof(inside))) {
                const float *r = (const float *)mapped.pData;
                fprintf(stderr, "rasterizing, %s%s: captured (%g %g %g %g | %g %g %g %g)\n", names[s], scissored ? ", scissored" : "", r[0], r[1], r[2], r[3],
                        r[4], r[5], r[6], r[7]);
                return 1;
            }
            ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
            EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)read, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
            /* x and y of 0.25 lie in pixel (2, 1) of 4 by 4. */
            const float *pixel = (const float *)((const char *)mapped.pData + mapped.RowPitch) + 4 * 2;
            if (memcmp(pixel, scissored ? black : inside + 4, 16)) {
                fprintf(stderr, "rasterizing, %s%s: pixel (%g %g %g %g)\n", names[s], scissored ? ", scissored" : "", pixel[0], pixel[1], pixel[2], pixel[3]);
                return 1;
            }
            ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)read, 0);
            staging->lpVtbl->Release(staging);
            so->lpVtbl->Release(so);
        }
        ctx->lpVtbl->RSSetState(ctx, NULL);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &no_view, NULL);
        ctx->lpVtbl->PSSetShader(ctx, NULL, NULL, 0);
        ctx->lpVtbl->GSSetShader(ctx, NULL, NULL, 0);
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &vstride, &zero);
        cut->lpVtbl->Release(cut);
        read->lpVtbl->Release(read);
        rtv->lpVtbl->Release(rtv);
        color->lpVtbl->Release(color);
        one->lpVtbl->Release(one);
        drawn->lpVtbl->Release(drawn);
        ps->lpVtbl->Release(ps);
    }

    /* DrawAuto from an offset past the 4 records written: nothing drawn, so nothing captured. */
    {
        D3D11_BUFFER_DESC ad = {.ByteWidth = 1024, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_VERTEX_BUFFER};
        D3D11_QUERY_DESC qd = {D3D11_QUERY_SO_STATISTICS, 0};
        D3D11_QUERY_DATA_SO_STATISTICS got = {1, 1};
        ID3D11Buffer *captured = NULL, *second = so_buffer(), *none = NULL;
        ID3D11Query *statistics = NULL;
        const UINT past = 256;
        EXPECT(second && d->lpVtbl->CreateBuffer(d, &ad, NULL, &captured) == S_OK && d->lpVtbl->CreateQuery(d, &qd, &statistics) == S_OK);
        ctx->lpVtbl->GSSetShader(ctx, vs_so, NULL, 0);
        ctx->lpVtbl->SOSetTargets(ctx, 1, &captured, &zero);
        ctx->lpVtbl->Draw(ctx, 4, 0);
        ctx->lpVtbl->SOSetTargets(ctx, 1, &second, &zero);
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &captured, &vstride, &past);
        ctx->lpVtbl->Begin(ctx, (ID3D11Asynchronous *)statistics);
        ctx->lpVtbl->DrawAuto(ctx);
        ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)statistics);
        while (ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)statistics, &got, sizeof(got), 0) == S_FALSE) {}
        if (got.NumPrimitivesWritten || got.PrimitivesStorageNeeded) {
            fprintf(stderr, "DrawAuto past the end: written %llu needed %llu\n", (unsigned long long)got.NumPrimitivesWritten,
                    (unsigned long long)got.PrimitivesStorageNeeded);
            return 1;
        }
        ctx->lpVtbl->SOSetTargets(ctx, 1, &none, &zero);
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vb, &vstride, &zero);
        statistics->lpVtbl->Release(statistics);
        captured->lpVtbl->Release(captured);
        second->lpVtbl->Release(second);
    }

    ctx->lpVtbl->ClearState(ctx);
    layout->lpVtbl->Release(layout);
    vb->lpVtbl->Release(vb);
    ib->lpVtbl->Release(ib);
    vs->lpVtbl->Release(vs);
    gs->lpVtbl->Release(gs);
    vs_so->lpVtbl->Release(vs_so);
    free(vs_code);
    free(gs_code);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("stream_output: ok\n");
    return 0;
}
