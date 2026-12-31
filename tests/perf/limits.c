// Steady D3D11 frames that need more of something than a cache or ring holds. Arguments: the shaders'
// directory, a case and its size. Prints the median time a frame held the thread, in microseconds, over 60 frames after 30,
// with two frames in flight.
//   targets N    N render targets, each drawn to with one depth buffer
//   discard N    N 64 KiB vertex buffers discarded and drawn with
//   large N      N 2 MiB vertex buffers discarded and drawn with
//   constants N 1,000 constant buffers discarded and drawn with, after N others were written once among 3 MiB of uploads each
//   textures N   N textures drawn with
//   fresh N      200 textures no frame has drawn with, after N others
//   queries N    N occlusion queries
//   predicated N N occlusion predicates of a draw each, then N draws predicated by them
//   states N     N rasterizer states, a pipeline each
//   kept N       fresh, with a list of one draw recorded first and kept all along
//   views N      N views of one structured buffer
//   lists N      N command lists of 4 draws each, whatever records them
// A case beginning with "d:" is recorded on a deferred context, whose time and its list's execution count.
#include <tezhip/d3d11.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define OK(x) do { HRESULT r_ = (x); if (r_ < 0) { fprintf(stderr, "line %d: %x\n", __LINE__, (unsigned)r_); exit(1); } } while (0)
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define FRAMES 90
#define WARM 30
static double now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e3; }
static int order(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static ID3D11Device *d;
static ID3D11DeviceContext *c;
static _Alignas(8) char code[65536];
static size_t load(const char *directory, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    size_t n = fread(code, 1, sizeof code, f);
    fclose(f);
    return n;
}
static ID3D11Buffer *buffer(UINT bytes, UINT bind) {
    const D3D11_BUFFER_DESC desc = {bytes, D3D11_USAGE_DYNAMIC, bind, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Buffer *made;
    OK(d->lpVtbl->CreateBuffer(d, &desc, NULL, &made));
    return made;
}
static const float quad[4][4] = {{-1, -1, 0, 1}, {-1, 1, 0, 1}, {1, -1, 0, 1}, {1, 1, 0, 1}};
static void discard(ID3D11Buffer *b, const void *data, size_t bytes) {
    D3D11_MAPPED_SUBRESOURCE m;
    OK(c->lpVtbl->Map(c, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
    memcpy(m.pData, data, bytes);
    c->lpVtbl->Unmap(c, (ID3D11Resource *)b, 0);
}
static ID3D11ShaderResourceView *texture(void) {
    const uint32_t white = ~0u;
    const D3D11_TEXTURE2D_DESC td = {1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    const D3D11_SUBRESOURCE_DATA data = {&white, 4, 0};
    ID3D11Texture2D *t;
    ID3D11ShaderResourceView *v;
    OK(d->lpVtbl->CreateTexture2D(d, &td, &data, &t));
    OK(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)t, NULL, &v));
    t->lpVtbl->Release(t);
    return v;
}

static ID3D11InputLayout *layout;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11RenderTargetView **views;
static ID3D11DepthStencilView *depth_view;
static ID3D11Buffer **buffers, **constants;
static ID3D11ShaderResourceView **textures;
static const UINT stride = 16, offset = 0;
static void bind(void) {
    const D3D11_VIEWPORT viewport = {0, 0, 16, 16, 0, 1};
    c->lpVtbl->RSSetViewports(c, 1, &viewport);
    c->lpVtbl->IASetInputLayout(c, layout);
    c->lpVtbl->IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    c->lpVtbl->VSSetShader(c, vs, NULL, 0);
    c->lpVtbl->PSSetShader(c, ps, NULL, 0);
    c->lpVtbl->IASetVertexBuffers(c, 0, 1, &buffers[0], &stride, &offset);
    c->lpVtbl->VSSetConstantBuffers(c, 0, 1, &constants[0]);
    c->lpVtbl->PSSetShaderResources(c, 0, 1, &textures[0]);
    c->lpVtbl->OMSetRenderTargets(c, 1, &views[0], depth_view);
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    const int deferred = !strncmp(argv[2], "d:", 2);
    const char *what = argv[2] + 2 * deferred;
    const int n = atoi(argv[3]);
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    OK(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &c));
    size_t size = load(argv[1], "vs");
    const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    OK(d->lpVtbl->CreateVertexShader(d, code, size, NULL, &vs));
    OK(d->lpVtbl->CreateInputLayout(d, &element, 1, code, size, &layout));
    size = load(argv[1], "ps");
    OK(d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps));
#define IS(name) (!strcmp(what, name))
    const int most = n > 1200 ? n : 1200;
    views = calloc(most, sizeof *views);
    buffers = calloc(most, sizeof *buffers);
    constants = calloc(1000, sizeof *constants);
    textures = calloc(n + 200 * FRAMES, sizeof *textures);
    ID3D11Query **queries = calloc(most, sizeof *queries);
    D3D11_TEXTURE2D_DESC td = {16, 16, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    for (int k = 0; k < (IS("targets") ? n : 1); k++) {
        ID3D11Texture2D *t;
        OK(d->lpVtbl->CreateTexture2D(d, &td, NULL, &t));
        OK(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)t, NULL, &views[k]));
    }
    td.Format = DXGI_FORMAT_D32_FLOAT; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D *depth;
    OK(d->lpVtbl->CreateTexture2D(d, &td, NULL, &depth));
    OK(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)depth, NULL, &depth_view));
    static char bytes[2 << 20];
    memcpy(bytes, quad, sizeof quad);
    const size_t vertex_bytes = IS("large") ? sizeof bytes : 65536;
    const int vertex_buffers = IS("discard") || IS("large") ? n : 1;
    for (int k = 0; k < vertex_buffers; k++) { buffers[k] = buffer(vertex_bytes, D3D11_BIND_VERTEX_BUFFER); discard(buffers[k], bytes, vertex_bytes); }
    const float still[4] = {0};
    const int drawn_constants = IS("constants") ? 1000 : 1;
    for (int k = 0; k < drawn_constants; k++) { constants[k] = buffer(256, D3D11_BIND_CONSTANT_BUFFER); discard(constants[k], still, 16); }
    const int kept = IS("kept"), fresh = IS("fresh") || kept;
    const int images = IS("textures") || fresh ? n : 1, all_images = fresh ? n + 200 * FRAMES : images;
    for (int k = 0; k < all_images; k++) textures[k] = texture();
    const D3D11_QUERY_DESC occlusion = {D3D11_QUERY_OCCLUSION, 0}, event = {D3D11_QUERY_EVENT, 0};
    if (IS("queries")) for (int k = 0; k < n; k++) OK(d->lpVtbl->CreateQuery(d, &occlusion, &queries[k]));
    const D3D11_QUERY_DESC predicate = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    if (IS("predicated")) for (int k = 0; k < n; k++) OK(d->lpVtbl->CreatePredicate(d, &predicate, (ID3D11Predicate **)&queries[k]));
    ID3D11Query *done[2];
    for (int k = 0; k < 2; k++) OK(d->lpVtbl->CreateQuery(d, &event, &done[k]));
    ID3D11RasterizerState **states = calloc(most, sizeof *states);
    if (IS("states"))
        for (int k = 0; k < n; k++) {
            const D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, k, 0, 0, TRUE, FALSE, FALSE, FALSE};
            OK(d->lpVtbl->CreateRasterizerState(d, &rd, &states[k]));
        }
    ID3D11DeviceContext *const immediate = c;
    ID3D11DeviceContext *recorder = NULL;
    if (deferred || IS("lists")) OK(d->lpVtbl->CreateDeferredContext(d, 0, &recorder));
    ID3D11CommandList **lists = calloc(most, sizeof *lists);
    bind();
    // Buffers written once each, that the uploads of a level's loading leave across the ring: each is discarded while the
    // GPU still reads what it held.
    if (IS("constants"))
        for (int k = 0; k < n; k++) {
            ID3D11Buffer *b = buffer(256, D3D11_BIND_CONSTANT_BUFFER);
            for (int twice = 0; twice < 2; twice++) {
                discard(b, still, 16);
                c->lpVtbl->VSSetConstantBuffers(c, 0, 1, &b);
                c->lpVtbl->Draw(c, 4, 0);
            }
            for (int u = 0; u < 48; u++) { discard(buffers[0], bytes, 65536); c->lpVtbl->Draw(c, 4, 0); }
        }
    if (kept) {
        c = recorder;
        bind();
        c->lpVtbl->Draw(c, 4, 0);
        OK(c->lpVtbl->FinishCommandList(c, FALSE, &lists[1]));
        c = immediate;
    }
    ID3D11ShaderResourceView **structured = calloc(most, sizeof *structured);
    ID3D11PixelShader *ps_views;
    if (IS("views")) {
        const D3D11_BUFFER_DESC bd = {16 * (UINT)n, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16};
        ID3D11Buffer *whole;
        OK(d->lpVtbl->CreateBuffer(d, &bd, NULL, &whole));
        for (int k = 0; k < n; k++) {
            const D3D11_SHADER_RESOURCE_VIEW_DESC vd = {.Format = DXGI_FORMAT_UNKNOWN, .ViewDimension = D3D11_SRV_DIMENSION_BUFFER, .Buffer = {{k}, {1}}};
            OK(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)whole, &vd, &structured[k]));
        }
        size = load(argv[1], "ps_views");
        OK(d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps_views));
    }
    double times[FRAMES];
    for (int frame = 0; frame < FRAMES; frame++) {
        BOOL is;
        if (frame > 1) for (HRESULT r; (r = immediate->lpVtbl->GetData(immediate, (ID3D11Asynchronous *)done[frame % 2], &is, sizeof is, 0)) != S_OK; usleep(20)) OK(r);
        const double start = now();
        if (deferred) { c = recorder; bind(); }
        if (IS("targets")) {
            for (int k = 0; k < n; k++) { c->lpVtbl->OMSetRenderTargets(c, 1, &views[k], depth_view); c->lpVtbl->Draw(c, 4, 0); }
        } else if (IS("discard") || IS("large")) {
            for (int k = 0; k < n; k++) {
                discard(buffers[k], bytes, vertex_bytes);
                c->lpVtbl->IASetVertexBuffers(c, 0, 1, &buffers[k], &stride, &offset);
                c->lpVtbl->Draw(c, 4, 0);
            }
        } else if (IS("constants")) {
            for (int k = 0; k < 1000; k++) {
                discard(constants[k], still, 16);
                c->lpVtbl->VSSetConstantBuffers(c, 0, 1, &constants[k]);
                c->lpVtbl->Draw(c, 4, 0);
            }
        } else if (IS("textures") || fresh) {
            const int first = fresh && frame >= WARM ? n + 200 * (frame - WARM) : 0, end = fresh && frame >= WARM ? first + 200 : n;
            for (int k = first; k < end; k++) { c->lpVtbl->PSSetShaderResources(c, 0, 1, &textures[k]); c->lpVtbl->Draw(c, 4, 0); }
        } else if (IS("predicated")) {
            for (int k = 0; k < n; k++) {
                c->lpVtbl->Begin(c, (ID3D11Asynchronous *)queries[k]);
                c->lpVtbl->Draw(c, 4, 0);
                c->lpVtbl->End(c, (ID3D11Asynchronous *)queries[k]);
            }
            for (int k = 0; k < n; k++) {
                c->lpVtbl->SetPredication(c, (ID3D11Predicate *)queries[k], 0);
                c->lpVtbl->Draw(c, 4, 0);
            }
            c->lpVtbl->SetPredication(c, NULL, 0);
        } else if (IS("queries")) {
            for (int k = 0; k < n; k++) {
                c->lpVtbl->Begin(c, (ID3D11Asynchronous *)queries[k]);
                c->lpVtbl->Draw(c, 4, 0);
                c->lpVtbl->End(c, (ID3D11Asynchronous *)queries[k]);
            }
        } else if (IS("views")) {
            c->lpVtbl->PSSetShader(c, ps_views, NULL, 0);
            for (int k = 0; k < n; k++) { c->lpVtbl->PSSetShaderResources(c, 0, 1, &structured[k]); c->lpVtbl->Draw(c, 4, 0); }
        } else if (IS("states")) {
            for (int k = 0; k < n; k++) { c->lpVtbl->RSSetState(c, states[k]); c->lpVtbl->Draw(c, 4, 0); }
        } else if (IS("lists")) {
            c = recorder;
            for (int k = 0; k < n; k++) {
                bind();
                for (int j = 0; j < 4; j++) c->lpVtbl->Draw(c, 4, 0);
                OK(c->lpVtbl->FinishCommandList(c, FALSE, &lists[k]));
            }
            c = immediate;
            for (int k = 0; k < n; k++) { c->lpVtbl->ExecuteCommandList(c, lists[k], FALSE); lists[k]->lpVtbl->Release(lists[k]); }
        } else return 2;
        if (deferred) {
            OK(c->lpVtbl->FinishCommandList(c, FALSE, &lists[0]));
            c = immediate;
            c->lpVtbl->ExecuteCommandList(c, lists[0], FALSE);
            lists[0]->lpVtbl->Release(lists[0]);
        }
        c->lpVtbl->End(c, (ID3D11Asynchronous *)done[frame % 2]);
        c->lpVtbl->Flush(c);
        times[frame] = now() - start;
    }
    qsort(times + WARM, FRAMES - WARM, sizeof times[0], order);
    printf("%.1f\n", times[WARM + (FRAMES - WARM) / 2]);
    return 0;
}
