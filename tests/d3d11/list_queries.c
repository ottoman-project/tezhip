/* Occlusion queries in command lists, begun and ended within a pass. A frame draws rectangles of
 * known areas, one a query, more than a pass's queries may be, with one query over them all, one over every third pair of
 * them, a predicate, one of nothing, a change of targets and maps between them. Frames alternate between a deferred context's
 * list, the immediate context and a list run twice (whose queries begin again), read three later, enough of them to take
 * every slot several times. On Metal a list of 100 queries is one pass (TEZHIP_REPLAY_COUNTS reports a line a pass).
 * Arguments: the shaders' directory (bias.vs_main and ps_level). */
#include <tezhip/d3d11.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            printf("line %d: %s\n", __LINE__, #x);                                                             \
            exit(1);                                                                                           \
        }                                                                                                      \
    } while (0)
enum { SIDE = 32, ROW = 700, ALL = ROW, THIRDS, PREDICATE, NOTHING, STATISTICS, COUNT, FRAMES = 24, BEHIND = 3 };

static uint8_t code[8192];
static size_t load(const char *directory, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/bias.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    EXPECT(f);
    size_t size = fread(code, 1, sizeof code, f);
    fclose(f);
    return size;
}
static ID3D11Device *d;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11RenderTargetView *views[2];
static ID3D11Buffer *constants;
static ID3D11ShaderResourceView *texture;

static UINT64 area(int k, int frame) { return (UINT64)((1 + (k + frame) % 31) * (1 + k / 31 % 31)); }
static void draw(ID3D11DeviceContext *c, int k, int frame) {
    const D3D11_VIEWPORT viewport = {0, 0, (float)(1 + (k + frame) % 31), (float)(1 + k / 31 % 31), 0, 1};
    c->lpVtbl->RSSetViewports(c, 1, &viewport);
    c->lpVtbl->Draw(c, 3, 0);
}
static void begin(ID3D11DeviceContext *c, ID3D11Query *q) { c->lpVtbl->Begin(c, (ID3D11Asynchronous *)q); }
static void end(ID3D11DeviceContext *c, ID3D11Query *q) { c->lpVtbl->End(c, (ID3D11Asynchronous *)q); }
static void bind(ID3D11DeviceContext *c) {
    c->lpVtbl->IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->lpVtbl->VSSetShader(c, vs, NULL, 0);
    c->lpVtbl->PSSetShader(c, ps, NULL, 0);
    c->lpVtbl->PSSetShaderResources(c, 0, 1, &texture);
    c->lpVtbl->OMSetRenderTargets(c, 1, &views[0], NULL);
}
/* The frame's calls; the sums the queries over several draws should give go to `sums`. */
static void frame_calls(ID3D11DeviceContext *c, ID3D11Query **q, int frame, UINT64 *sums) {
    sums[0] = sums[1] = 0;
    bind(c);
    begin(c, q[NOTHING]);
    end(c, q[NOTHING]);
    begin(c, q[ALL]);
    for (int k = 0; k < ROW; k++) {
        if (k == 6) begin(c, q[THIRDS]);
        begin(c, q[k]);
        draw(c, k, frame);
        end(c, q[k]);
        /* A draw only the queries over several count. */
        if (k % 7 == 0) draw(c, k, frame);
        const UINT64 drawn = area(k, frame) * (k % 7 == 0 ? 2 : 1);
        sums[0] += drawn;
        if (k >= 6 && k < 300) sums[1] += drawn;
        if (k == 299) end(c, q[THIRDS]);
        if (k == 150) c->lpVtbl->OMSetRenderTargets(c, 1, &views[1], NULL);
        if (k % 97 == 5) {
            D3D11_MAPPED_SUBRESOURCE m;
            EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &m) == S_OK);
            memset(m.pData, 0, 256);
            c->lpVtbl->Unmap(c, (ID3D11Resource *)constants, 0);
        }
        if (k == 400) {
            begin(c, q[STATISTICS]);
            begin(c, q[PREDICATE]);
            draw(c, k, frame);
            end(c, q[PREDICATE]);
            end(c, q[STATISTICS]);
            sums[0] += area(k, frame);
        }
    }
    end(c, q[ALL]);
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    setenv("TEZHIP_REPLAY_COUNTS", "1", 1);
    char path[] = "/tmp/tezhip_list_queries.XXXXXX";
    const int written = mkstemp(path);
    FILE *log = fopen(path, "r");
    EXPECT(written >= 0 && log && dup2(written, 2) == 2);
    unlink(path);
    const char *target = getenv("TEZHIP_D3D11_TARGET");
    const int metal = !target || !strcmp(target, "metal");
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11DeviceContext *c, *recorder;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &c) == S_OK);
    EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &recorder) == S_OK);
    size_t size = load(argv[1], "vs_main");
    EXPECT(d->lpVtbl->CreateVertexShader(d, code, size, NULL, &vs) == S_OK);
    size = load(argv[1], "ps_level");
    EXPECT(d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps) == S_OK);
    const D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    for (int k = 0; k < 2; k++) {
        ID3D11Texture2D *t;
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &t) == S_OK);
        EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)t, NULL, &views[k]) == S_OK);
    }
    D3D11_TEXTURE2D_DESC sd = td;
    sd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *sampled;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &sd, NULL, &sampled) == S_OK);
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)sampled, NULL, &texture) == S_OK);
    const D3D11_BUFFER_DESC bd = {256, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &constants) == S_OK);
    static ID3D11Query *queries[BEHIND][COUNT];
    for (int s = 0; s < BEHIND; s++)
        for (int k = 0; k < COUNT; k++) {
            const D3D11_QUERY_DESC qd = {k == PREDICATE ? D3D11_QUERY_OCCLUSION_PREDICATE : k == STATISTICS ? D3D11_QUERY_PIPELINE_STATISTICS : D3D11_QUERY_OCCLUSION, 0};
            EXPECT(d->lpVtbl->CreateQuery(d, &qd, &queries[s][k]) == S_OK);
        }

    /* 100 queries in a list. */
    bind(recorder);
    for (int k = 0; k < 100; k++) { begin(recorder, queries[0][k]); draw(recorder, k, 0); end(recorder, queries[0][k]); }
    ID3D11CommandList *list;
    EXPECT(recorder->lpVtbl->FinishCommandList(recorder, 0, &list) == S_OK);
    c->lpVtbl->ExecuteCommandList(c, list, 0);
    list->lpVtbl->Release(list);
    UINT64 got;
    HRESULT status;
    for (int k = 0; k < 100; k++) {
        while ((status = c->lpVtbl->GetData(c, (ID3D11Asynchronous *)queries[0][k], &got, sizeof got, 0)) == S_FALSE) usleep(50);
        if (status != S_OK || got != area(k, 0)) { printf("query %d: %x, %llu, not %llu\n", k, (unsigned)status, got, area(k, 0)); return 1; }
    }
    int passes = 0;
    char line[512];
    fflush(stderr);
    while (fgets(line, sizeof line, log)) if (strstr(line, "tezhip_replay backend=metal")) passes++;
    if (metal && passes != 1) { printf("100 queries took %d passes\n", passes); return 1; }

    UINT64 sums[BEHIND][2];
    int wrong = 0;
    for (int frame = 0; frame < FRAMES + BEHIND; frame++) {
        ID3D11Query **q = queries[frame % BEHIND];
        const int before = frame - BEHIND;
        for (int k = 0; before >= 0 && k < COUNT; k++) {
            D3D11_QUERY_DATA_PIPELINE_STATISTICS s;
            BOOL any = 0;
            void *to = k == STATISTICS ? (void *)&s : k == PREDICATE ? (void *)&any : (void *)&got;
            const UINT bytes = k == STATISTICS ? sizeof s : k == PREDICATE ? sizeof any : sizeof got;
            while ((status = c->lpVtbl->GetData(c, (ID3D11Asynchronous *)q[k], to, bytes, 0)) == S_FALSE) usleep(50);
            EXPECT(status == S_OK);
            const UINT64 wanted = k == ALL ? sums[frame % BEHIND][0] : k == THIRDS ? sums[frame % BEHIND][1] : k == NOTHING ? 0 : area(k, before);
            const int right = k == PREDICATE ? any : k == STATISTICS ? s.PSInvocations == area(400, before) && s.IAVertices == 3 : got == wanted;
            if (!right && wrong++ < 10) printf("frame %d (%d), query %d: %llu, not %llu\n", before, before % 3, k, got, wanted);
        }
        if (frame >= FRAMES) continue;
        if (frame % 3 == 1) {
            frame_calls(c, q, frame, sums[frame % BEHIND]);
        } else {
            frame_calls(recorder, q, frame, sums[frame % BEHIND]);
            EXPECT(recorder->lpVtbl->FinishCommandList(recorder, 0, &list) == S_OK);
            for (int n = 0; n < (frame % 3 == 2 ? 2 : 1); n++) c->lpVtbl->ExecuteCommandList(c, list, 0);
            list->lpVtbl->Release(list);
        }
        c->lpVtbl->Flush(c);
    }
    EXPECT(d->lpVtbl->GetDeviceRemovedReason(d) == S_OK);
    printf("list_queries: %d wrong\n", wrong);
    return wrong != 0;
}
