/* Predication. Objects are one-pixel rectangles, each predicated by an occlusion predicate of its
 * own: two in three passed a sample, and half are kept by a zero result. They are drawn plainly and indexed, from first and
 * base vertices past 0 (whose SV_VertexID starts at 0 whatever they are), in the frame that made the predicates and after
 * their results were read, right after their queries and behind all of them, on the immediate context and in a command list,
 * for enough frames that the queries' slots are taken again. Other calls are predicated too: clears, copies, updates, mip
 * generation, resolves, dispatches, tiles aside, and indirect draws. Predicates never issued or being counted skip nothing,
 * hints may only skip where they should, and a Present-less frame of 300 objects takes few passes on Metal
 * (TEZHIP_REPLAY_COUNTS). Arguments: the shaders' directory (bias.vs_main, bias.ps_level, compute.cs_write). */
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
enum { SIDE = 32, ROW = 300, FRAMES = 40 };

static uint8_t code[8192];
static size_t load(const char *directory, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    EXPECT(f);
    size_t size = fread(code, 1, sizeof code, f);
    fclose(f);
    return size;
}
static ID3D11Device *d;
static ID3D11DeviceContext *c;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11Texture2D *images[2], *staging;
static ID3D11RenderTargetView *views[2];
static ID3D11ShaderResourceView *texture;
static ID3D11Buffer *indices;

static void begin(ID3D11DeviceContext *x, ID3D11Predicate *q) { x->lpVtbl->Begin(x, (ID3D11Asynchronous *)q); }
static void end(ID3D11DeviceContext *x, ID3D11Predicate *q) { x->lpVtbl->End(x, (ID3D11Asynchronous *)q); }
static void cell(ID3D11DeviceContext *x, int k) {
    const D3D11_VIEWPORT viewport = {(float)(k % SIDE), (float)(k / SIDE), 1, 1, 0, 1};
    x->lpVtbl->RSSetViewports(x, 1, &viewport);
}
static void bind(ID3D11DeviceContext *x, int target) {
    x->lpVtbl->IASetPrimitiveTopology(x, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    x->lpVtbl->VSSetShader(x, vs, NULL, 0);
    x->lpVtbl->PSSetShader(x, ps, NULL, 0);
    x->lpVtbl->PSSetShaderResources(x, 0, 1, &texture);
    x->lpVtbl->IASetIndexBuffer(x, indices, DXGI_FORMAT_R16_UINT, 0);
    x->lpVtbl->OMSetRenderTargets(x, 1, &views[target], NULL);
}
static int visible(int k, int frame) { return (k + frame) % 3 != 0; }
/* Predicate k's query: a pixel passes, or nothing is drawn. */
static void count(ID3D11DeviceContext *x, ID3D11Predicate *p, int k, int frame) {
    begin(x, p);
    if (visible(k, frame)) { cell(x, k); x->lpVtbl->Draw(x, 3, 0); }
    end(x, p);
}
static int skipped(int k, int frame) { return visible(k, frame) == (k / 2) % 2; }
static void object(ID3D11DeviceContext *x, ID3D11Predicate *p, int k) {
    x->lpVtbl->SetPredication(x, p, (k / 2) % 2);
    cell(x, k);
    switch (k % 4) {
        case 0: x->lpVtbl->Draw(x, 3, 0); break;
        case 1: x->lpVtbl->Draw(x, 3, 6); break;
        case 2: x->lpVtbl->DrawIndexed(x, 3, 3, 0); break;
        default: x->lpVtbl->DrawInstanced(x, 3, 2, 3, 5); break;
    }
}
static int wrong;
static void pixels(ID3D11Texture2D *from, uint32_t *to) {
    c->lpVtbl->SetPredication(c, NULL, 0);
    c->lpVtbl->CopySubresourceRegion(c, (ID3D11Resource *)staging, 0, 0, 0, 0, (ID3D11Resource *)from, 0, NULL);
    D3D11_MAPPED_SUBRESOURCE m;
    EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m) == S_OK);
    for (int y = 0; y < SIDE; y++) memcpy(to + y * SIDE, (uint8_t *)m.pData + y * m.RowPitch, SIDE * 4);
    c->lpVtbl->Unmap(c, (ID3D11Resource *)staging, 0);
}
/* The objects' target: `may` allows an object drawn that need not be. */
static void check(const char *what, int frame, int may) {
    static uint32_t got[SIDE * SIDE];
    pixels(images[0], got);
    for (int k = 0; k < ROW; k++) {
        const int drawn = got[k] != 0;
        if (drawn == skipped(k, frame) && !(drawn && may) && wrong++ < 12) printf("%s, frame %d, object %d: %s\n", what, frame, k, drawn ? "drawn" : "skipped");
    }
}
static BOOL result(ID3D11Predicate *p) {
    BOOL any = 0;
    HRESULT status;
    while ((status = c->lpVtbl->GetData(c, (ID3D11Asynchronous *)p, &any, sizeof any, 0)) == S_FALSE) usleep(20);
    EXPECT(status == S_OK);
    return any;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    setenv("TEZHIP_REPLAY_COUNTS", "1", 1);
    char path[] = "/tmp/tezhip_predication.XXXXXX";
    const int written = mkstemp(path);
    FILE *log = fopen(path, "r");
    EXPECT(written >= 0 && log && dup2(written, 2) == 2);
    unlink(path);
    const char *target = getenv("TEZHIP_D3D11_TARGET");
    const int metal = !target || !strcmp(target, "metal");
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11DeviceContext *recorder;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &c) == S_OK);
    EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &recorder) == S_OK);
    size_t size = load(argv[1], "bias.vs_main");
    EXPECT(d->lpVtbl->CreateVertexShader(d, code, size, NULL, &vs) == S_OK);
    size = load(argv[1], "bias.ps_level");
    EXPECT(d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps) == S_OK);
    static uint32_t white[SIDE * SIDE], got[SIDE * SIDE];
    memset(white, 0xff, sizeof white);
    const D3D11_SUBRESOURCE_DATA filled = {white, SIDE * 4, 0};
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    for (int k = 0; k < 2; k++) {
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &images[k]) == S_OK);
        EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)images[k], NULL, &views[k]) == S_OK);
    }
    D3D11_TEXTURE2D_DESC sd = td;
    sd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *sampled;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &sd, &filled, &sampled) == S_OK);
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)sampled, NULL, &texture) == S_OK);
    sd.BindFlags = 0;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &sd, NULL, &staging) == S_OK);
    const uint16_t order[6] = {0, 0, 0, 0, 1, 2};
    const D3D11_BUFFER_DESC id = {sizeof order, D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    const D3D11_SUBRESOURCE_DATA ordered = {order, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &id, &ordered, &indices) == S_OK);
    static ID3D11Predicate *p[ROW], *hints[ROW];
    const D3D11_QUERY_DESC qd = {D3D11_QUERY_OCCLUSION_PREDICATE, 0}, hd = {D3D11_QUERY_OCCLUSION_PREDICATE, D3D11_QUERY_MISC_PREDICATEHINT};
    for (int k = 0; k < ROW; k++) EXPECT(d->lpVtbl->CreatePredicate(d, &qd, &p[k]) == S_OK && d->lpVtbl->CreatePredicate(d, &hd, &hints[k]) == S_OK);
    const float black[4] = {0, 0, 0, 0}, full[4] = {1, 1, 1, 1};
#define CLEAR(x) ((x)->lpVtbl->ClearRenderTargetView((x), views[0], black))

    for (int frame = 0; frame < FRAMES; frame++) {
        ID3D11DeviceContext *x = frame % 4 == 3 ? recorder : c;
        const char *what = "";
        CLEAR(c);
        if (frame % 4 == 0) {
            what = "behind their queries";
            bind(x, 1);
            for (int k = 0; k < ROW; k++) count(x, p[k], k, frame);
            bind(x, 0);
            for (int k = 0; k < ROW; k++) object(x, p[k], k);
        } else if (frame % 4 == 1) {
            what = "each after its query";
            for (int k = 0; k < ROW; k++) { bind(x, 1); x->lpVtbl->SetPredication(x, NULL, 0); count(x, p[k], k, frame); bind(x, 0); object(x, p[k], k); }
        } else if (frame % 4 == 2) {
            what = "after reading their results";
            bind(x, 1);
            for (int k = 0; k < ROW; k++) count(x, p[k], k, frame);
            for (int k = 0; k < ROW; k++) EXPECT(result(p[k]) == visible(k, frame));
            bind(x, 0);
            for (int k = 0; k < ROW; k++) object(x, p[k], k);
        } else {
            what = "in a list";
            bind(x, 1);
            for (int k = 0; k < ROW; k++) count(x, p[k], k, frame);
            bind(x, 0);
            for (int k = 0; k < ROW; k++) object(x, p[k], k);
            ID3D11CommandList *list;
            EXPECT(x->lpVtbl->FinishCommandList(x, 0, &list) == S_OK);
            c->lpVtbl->ExecuteCommandList(c, list, 0);
            list->lpVtbl->Release(list);
        }
        check(what, frame, 0);
        if (frame == 0) {
            int passes = 0;
            char line[512];
            fflush(stderr);
            while (fgets(line, sizeof line, log)) if (strstr(line, "tezhip_replay backend=metal")) passes++;
            printf("predication: %d objects in %d passes\n", ROW, passes);
            if (metal && passes > 8) wrong++;
        }
    }
    /* Hints: in their frame, anything kept is drawn; read, they skip. */
    for (int way = 0; way < 2; way++) {
        CLEAR(c);
        bind(c, 1);
        for (int k = 0; k < ROW; k++) count(c, hints[k], k, way);
        if (way) for (int k = 0; k < ROW; k++) EXPECT(result(hints[k]) == visible(k, way));
        bind(c, 0);
        for (int k = 0; k < ROW; k++) object(c, hints[k], k);
        check(way ? "hints read" : "hints", way, !way);
    }

    /* The other calls, each into an image (or a buffer) of its own: skipped by `none` at 0, kept at 1, both of a result the
     * GPU has yet to give and of one read. */
    ID3D11Texture2D *image, *many;
    ID3D11RenderTargetView *into, *all;
    ID3D11ShaderResourceView *chain;
    ID3D11UnorderedAccessView *unordered;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    td.MipLevels = 2;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &image) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)image, NULL, &into) == S_OK);
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)image, NULL, &chain) == S_OK);
    EXPECT(d->lpVtbl->CreateUnorderedAccessView(d, (ID3D11Resource *)image, NULL, &unordered) == S_OK);
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    td.MipLevels = 1;
    td.MiscFlags = 0;
    td.SampleDesc.Count = 4;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &many) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)many, NULL, &all) == S_OK);
    c->lpVtbl->ClearRenderTargetView(c, all, full);
    const UINT arguments[4] = {3, 1, 0, 0};
    const D3D11_BUFFER_DESC ad = {16, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
    const D3D11_SUBRESOURCE_DATA argued = {arguments, 0, 0};
    ID3D11Buffer *args;
    EXPECT(d->lpVtbl->CreateBuffer(d, &ad, &argued, &args) == S_OK);
    ID3D11DeviceContext1 *c1;
    EXPECT(c->lpVtbl->QueryInterface(c, &IID_ID3D11DeviceContext1, (void **)&c1) == S_OK);
    static const char *const names[] = {"ClearRenderTargetView", "ClearView", "ClearUnorderedAccessViewFloat", "CopyResource", "CopySubresourceRegion",
                                        "UpdateSubresource", "ResolveSubresource", "DrawInstancedIndirect", "GenerateMips"};
    enum { CALLS = sizeof names / sizeof names[0] };
    ID3D11Predicate *none = p[0];
    for (int call = 0; call < CALLS; call++)
        for (int way = 0; way < 4; way++) {
            const int kept = way & 1;
            c->lpVtbl->SetPredication(c, NULL, 0);
            c->lpVtbl->ClearRenderTargetView(c, into, call == 8 ? full : black);
            bind(c, 1);
            begin(c, none);
            end(c, none);
            if (way & 2) EXPECT(!result(none));
            c->lpVtbl->OMSetRenderTargets(c, 1, &into, NULL);
            const D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
            const D3D11_RECT rect = {0, 0, SIDE, SIDE};
            c->lpVtbl->RSSetViewports(c, 1, &viewport);
            c->lpVtbl->SetPredication(c, none, kept);
            switch (call) {
                case 0: c->lpVtbl->ClearRenderTargetView(c, into, full); break;
                case 1: c1->lpVtbl->ClearView(c1, (ID3D11View *)into, full, &rect, 1); break;
                case 2: c->lpVtbl->ClearUnorderedAccessViewFloat(c, unordered, full); break;
                case 3: c->lpVtbl->CopyResource(c, (ID3D11Resource *)images[1], (ID3D11Resource *)sampled); break;
                case 4: c->lpVtbl->CopySubresourceRegion(c, (ID3D11Resource *)image, 0, 0, 0, 0, (ID3D11Resource *)sampled, 0, NULL); break;
                case 5: c->lpVtbl->UpdateSubresource(c, (ID3D11Resource *)image, 0, NULL, white, SIDE * 4, 0); break;
                case 6: c->lpVtbl->ResolveSubresource(c, (ID3D11Resource *)image, 0, (ID3D11Resource *)many, 0, DXGI_FORMAT_R8G8B8A8_UNORM); break;
                case 7: c->lpVtbl->DrawInstancedIndirect(c, args, 0); break;
                case 8: {
                    /* Level 1 is black, level 0 white. */
                    c->lpVtbl->SetPredication(c, NULL, 0);
                    static uint32_t zeros[SIDE * SIDE];
                    c->lpVtbl->UpdateSubresource(c, (ID3D11Resource *)image, 1, NULL, zeros, SIDE * 2, 0);
                    c->lpVtbl->SetPredication(c, none, kept);
                    c->lpVtbl->GenerateMips(c, chain);
                    c->lpVtbl->SetPredication(c, NULL, 0);
                    c->lpVtbl->ClearRenderTargetView(c, views[1], black);
                    c->lpVtbl->CopySubresourceRegion(c, (ID3D11Resource *)images[1], 0, 0, 0, 0, (ID3D11Resource *)image, 1, NULL);
                }
            }
            if (call == 3) {
                pixels(images[1], got);
                c->lpVtbl->ClearRenderTargetView(c, views[1], black);
            } else {
                pixels(call == 8 ? images[1] : image, got);
            }
            /* The predicate images[1] served was cleared below. */
            if ((got[0] != 0) != kept && wrong++ < 12) printf("%s, %s, a result %s: %08x\n", names[call], kept ? "kept" : "skipped", way & 2 ? "read" : "awaited", got[0]);
            c->lpVtbl->ClearRenderTargetView(c, views[1], black);
        }

    /* A dispatch, counted by pipeline statistics. */
    ID3D11ComputeShader *cs;
    ID3D11Query *statistics;
    const D3D11_QUERY_DESC pd = {D3D11_QUERY_PIPELINE_STATISTICS, 0};
    size = load(argv[1], "compute.cs_write");
    EXPECT(d->lpVtbl->CreateComputeShader(d, code, size, NULL, &cs) == S_OK && d->lpVtbl->CreateQuery(d, &pd, &statistics) == S_OK);
    c->lpVtbl->CSSetShader(c, cs, NULL, 0);
    for (int kept = 0; kept < 2; kept++) {
        c->lpVtbl->Begin(c, (ID3D11Asynchronous *)statistics);
        c->lpVtbl->SetPredication(c, none, kept);
        c->lpVtbl->Dispatch(c, 1, 1, 1);
        c->lpVtbl->SetPredication(c, NULL, 0);
        c->lpVtbl->End(c, (ID3D11Asynchronous *)statistics);
        D3D11_QUERY_DATA_PIPELINE_STATISTICS s;
        HRESULT status;
        while ((status = c->lpVtbl->GetData(c, (ID3D11Asynchronous *)statistics, &s, sizeof s, 0)) == S_FALSE) usleep(20);
        EXPECT(status == S_OK);
        if ((s.CSInvocations != 0) != kept && wrong++ < 12) printf("Dispatch, %s: %llu\n", kept ? "kept" : "skipped", s.CSInvocations);
    }

    /* Never issued, and counting: nothing is skipped. */
    ID3D11Predicate *fresh;
    EXPECT(d->lpVtbl->CreatePredicate(d, &qd, &fresh) == S_OK);
    for (int way = 0; way < 2; way++) {
        CLEAR(c);
        bind(c, 0);
        if (way) begin(c, fresh);
        c->lpVtbl->SetPredication(c, fresh, 0);
        cell(c, 0);
        c->lpVtbl->Draw(c, 3, 0);
        if (way) end(c, fresh);
        pixels(images[0], got);
        if (!got[0]) { wrong++; printf("a predicate %s skipped a draw\n", way ? "counting" : "never issued"); }
    }
    EXPECT(d->lpVtbl->GetDeviceRemovedReason(d) == S_OK);
    printf("predication: %d wrong\n", wrong);
    return wrong != 0;
}
