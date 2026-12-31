// The frame in which a game first draws new materials, through D3D11 or, with HITCH9, D3D9: how long its
// draws hold the thread and how long until the GPU has done it, in milliseconds. Shaders are created two seconds before, as while
// loading. Three frames: every material's first draw, their first draw blended (new pipelines of compiled shaders), and one
// with nothing new. hitch.py builds it, compiles the shaders and pairs builds. Arguments: the shaders' directory, the materials, and
// the seconds between creating the shaders and drawing (2).
#ifdef HITCH9
#include <tezhip/d3d9.h>
void *layer_metal(double width, double height);
#else
#include <tezhip/d3d11.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define OK(x) do { HRESULT r_ = (x); if (r_ < 0) { fprintf(stderr, "line %d: %x\n", __LINE__, (unsigned)r_); exit(1); } } while (0)
#define MOST 1024
#define SIZE 64
static double now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6; }
static _Alignas(8) char code[65536];
static size_t load(const char *dir, const char *stage, int k) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s%d", dir, stage, k);
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    size_t n = fread(code, 1, sizeof code, f);
    fclose(f);
    return n;
}
static const float quad[4][8] = {{-1, -1, 0, 0, 0, 1, 0, 0}, {-1, 1, 0, 0, 0, 1, 0, 1}, {1, -1, 0, 0, 0, 1, 1, 0}, {1, 1, 0, 0, 0, 1, 1, 1}};
static const char *const names[3] = {"first", "blended", "again"};

int main(int argc, char **argv) {
    const int count = argc > 2 ? atoi(argv[2]) : 16;
    if (argc < 2 || count < 1 || count > MOST) return 2;
#ifdef HITCH9
    HWND window = NULL;
    OK(tezhip_d3d9_window_from_layer(layer_metal(SIZE, SIZE), &window));
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = window, .BackBufferWidth = SIZE,
                                .BackBufferHeight = SIZE, .BackBufferFormat = D3DFMT_X8R8G8B8};
    IDirect3DDevice9 *d;
    OK(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d));
    IDirect3DVertexShader9 *vs[MOST];
    IDirect3DPixelShader9 *ps[MOST];
    for (int k = 0; k < count; k++) {
        load(argv[1], "vs9.", k); OK(d->lpVtbl->CreateVertexShader(d, (const DWORD *)code, &vs[k]));
        load(argv[1], "ps9.", k); OK(d->lpVtbl->CreatePixelShader(d, (const DWORD *)code, &ps[k]));
    }
    IDirect3DQuery9 *done;
    OK(d->lpVtbl->CreateQuery(d, D3DQUERYTYPE_EVENT, &done));
    OK(d->lpVtbl->SetFVF(d, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1));
    OK(d->lpVtbl->SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE));
    OK(d->lpVtbl->SetRenderState(d, D3DRS_ZENABLE, D3DZB_FALSE));
    OK(d->lpVtbl->SetRenderState(d, D3DRS_SRCBLEND, D3DBLEND_ONE));
    OK(d->lpVtbl->SetRenderState(d, D3DRS_DESTBLEND, D3DBLEND_ONE));
#else
    ID3D11Device *d;
    ID3D11DeviceContext *c;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    OK(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &c));
    ID3D11VertexShader *vs[MOST];
    ID3D11PixelShader *ps[MOST];
    ID3D11InputLayout *layout = NULL;
    const D3D11_INPUT_ELEMENT_DESC elements[3] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}, {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    for (int k = 0; k < count; k++) {
        size_t n = load(argv[1], "vs11.", k);
        OK(d->lpVtbl->CreateVertexShader(d, code, n, NULL, &vs[k]));
        if (!k) OK(d->lpVtbl->CreateInputLayout(d, elements, 3, code, n, &layout));
        n = load(argv[1], "ps11.", k);
        OK(d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps[k]));
    }
    D3D11_TEXTURE2D_DESC td = {SIZE, SIZE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *target;
    ID3D11RenderTargetView *view;
    OK(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target));
    OK(d->lpVtbl->CreateRenderTargetView(d, (void *)target, NULL, &view));
    const D3D11_BUFFER_DESC bd = {sizeof quad, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    const D3D11_SUBRESOURCE_DATA data = {quad, 0, 0};
    ID3D11Buffer *vertices;
    OK(d->lpVtbl->CreateBuffer(d, &bd, &data, &vertices));
    D3D11_BLEND_DESC blend = {.RenderTarget = {{1, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15}}};
    ID3D11BlendState *added;
    OK(d->lpVtbl->CreateBlendState(d, &blend, &added));
    const D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT, 0};
    ID3D11Query *done;
    OK(d->lpVtbl->CreateQuery(d, &qd, &done));
    const D3D11_VIEWPORT viewport = {0, 0, SIZE, SIZE, 0, 1};
    const UINT stride = 32, offset = 0;
    c->lpVtbl->RSSetViewports(c, 1, &viewport);
    c->lpVtbl->OMSetRenderTargets(c, 1, &view, NULL);
    c->lpVtbl->IASetInputLayout(c, layout);
    c->lpVtbl->IASetVertexBuffers(c, 0, 1, &vertices, &stride, &offset);
    c->lpVtbl->IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
#endif
    usleep((useconds_t)((argc > 3 ? atof(argv[3]) : 2) * 1e6));
    for (int frame = 0; frame < 3; frame++) {
        const double start = now();
#ifdef HITCH9
        OK(d->lpVtbl->BeginScene(d));
        OK(d->lpVtbl->SetRenderState(d, D3DRS_ALPHABLENDENABLE, frame != 0));
        for (int k = 0; k < count; k++) {
            OK(d->lpVtbl->SetVertexShader(d, vs[k]));
            OK(d->lpVtbl->SetPixelShader(d, ps[k]));
            OK(d->lpVtbl->DrawPrimitiveUP(d, D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]));
        }
        OK(d->lpVtbl->EndScene(d));
        const double drawn = now();
        OK(done->lpVtbl->Issue(done, D3DISSUE_END));
        while (done->lpVtbl->GetData(done, NULL, 0, D3DGETDATA_FLUSH) != S_OK) usleep(50);
#else
        const float factor[4] = {0};
        c->lpVtbl->OMSetBlendState(c, frame ? added : NULL, factor, ~0u);
        for (int k = 0; k < count; k++) {
            c->lpVtbl->VSSetShader(c, vs[k], NULL, 0);
            c->lpVtbl->PSSetShader(c, ps[k], NULL, 0);
            c->lpVtbl->Draw(c, 4, 0);
        }
        const double drawn = now();
        c->lpVtbl->End(c, (void *)done);
        c->lpVtbl->Flush(c);
        BOOL is = 0;
        while (c->lpVtbl->GetData(c, (void *)done, &is, sizeof is, 0) != S_OK) usleep(50);
#endif
        printf("%s %.3f %.3f\n", names[frame], drawn - start, now() - start);
    }
#ifdef HITCH9
    IDirect3DSurface9 *back, *copy;
    OK(d->lpVtbl->GetRenderTarget(d, 0, &back));
    OK(d->lpVtbl->CreateOffscreenPlainSurface(d, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL));
    OK(d->lpVtbl->GetRenderTargetData(d, back, copy));
    D3DLOCKED_RECT locked;
    OK(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY));
    const uint32_t pixel = ((uint32_t *)locked.pBits)[0] & 0xffffff;
#else
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *copy;
    OK(d->lpVtbl->CreateTexture2D(d, &td, NULL, &copy));
    c->lpVtbl->CopyResource(c, (void *)copy, (void *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    OK(c->lpVtbl->Map(c, (void *)copy, 0, D3D11_MAP_READ, 0, &mapped));
    const uint32_t pixel = ((uint32_t *)mapped.pData)[0] & 0xffffff;
#endif
    if (pixel != 0xffffff) { fprintf(stderr, "the blended materials summed to %06x\n", pixel); return 1; }
    return 0;
}
