// tests/perf/limits.c for D3D9. Arguments: a case and its size.
//   same N      one 16 KiB dynamic vertex buffer discarded and drawn with N times
//   discard N   N of them, once each
//   targets N   N render targets, each drawn to with one depth buffer
//   fresh N     200 textures no frame has drawn with, after N others
#include <tezhip/d3d9.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
void *layer_metal(double width, double height);
#define OK(x) do { HRESULT r_ = (x); if (r_ < 0) { fprintf(stderr, "line %d: %x\n", __LINE__, (unsigned)r_); exit(1); } } while (0)
#define FRAMES 90
#define WARM 30
#define BYTES 16384
static double now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e3; }
static int order(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    const char *what = argv[1];
    const int n = atoi(argv[2]), targets = !strcmp(what, "targets"), same = !strcmp(what, "same"), fresh = !strcmp(what, "fresh");
    HWND window = NULL;
    OK(tezhip_d3d9_window_from_layer(layer_metal(16, 16), &window));
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = window, .BackBufferWidth = 16,
                                .BackBufferHeight = 16, .BackBufferFormat = D3DFMT_X8R8G8B8, .EnableAutoDepthStencil = TRUE, .AutoDepthStencilFormat = D3DFMT_D24S8};
    IDirect3DDevice9 *d;
    OK(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d));
    IDirect3DVertexBuffer9 **buffers = calloc(n, sizeof *buffers);
    IDirect3DSurface9 **surfaces = calloc(n, sizeof *surfaces);
    static const float quad[4][4] = {{-1, -1, 0, 1}, {-1, 1, 0, 1}, {1, -1, 0, 1}, {1, 1, 0, 1}};
    static char bytes[BYTES];
    memcpy(bytes, quad, sizeof quad);
    for (int k = 0; k < (targets || same || fresh ? 1 : n); k++) {
        void *p;
        OK(d->lpVtbl->CreateVertexBuffer(d, BYTES, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFVF_XYZW, D3DPOOL_DEFAULT, &buffers[k], NULL));
        OK(buffers[k]->lpVtbl->Lock(buffers[k], 0, 0, &p, D3DLOCK_DISCARD));
        memcpy(p, bytes, BYTES);
        OK(buffers[k]->lpVtbl->Unlock(buffers[k]));
    }
    if (targets) for (int k = 0; k < n; k++) OK(d->lpVtbl->CreateRenderTarget(d, 16, 16, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &surfaces[k], NULL));
    const int images = fresh ? n + 200 * FRAMES : 0;
    IDirect3DTexture9 **textures = calloc(images + 1, sizeof *textures);
    for (int k = 0; k < images; k++) OK(d->lpVtbl->CreateTexture(d, 4, 4, 1, D3DUSAGE_DYNAMIC, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &textures[k], NULL));
    IDirect3DQuery9 *done[2];
    for (int k = 0; k < 2; k++) OK(d->lpVtbl->CreateQuery(d, D3DQUERYTYPE_EVENT, &done[k]));
    OK(d->lpVtbl->SetFVF(d, D3DFVF_XYZ));
    OK(d->lpVtbl->SetRenderState(d, D3DRS_LIGHTING, FALSE));
    OK(d->lpVtbl->SetStreamSource(d, 0, buffers[0], 0, 16));
    double times[FRAMES];
    for (int frame = 0; frame < FRAMES; frame++) {
        if (frame > 1) for (HRESULT r; (r = done[frame % 2]->lpVtbl->GetData(done[frame % 2], NULL, 0, D3DGETDATA_FLUSH)) != S_OK; usleep(20)) OK(r);
        const double start = now();
        OK(d->lpVtbl->BeginScene(d));
        const int from = fresh && frame >= WARM ? n + 200 * (frame - WARM) : 0, end = fresh && frame >= WARM ? from + 200 : n;
        for (int k = from; k < end; k++) {
            if (fresh) OK(d->lpVtbl->SetTexture(d, 0, (IDirect3DBaseTexture9 *)textures[k]));
            else if (targets) OK(d->lpVtbl->SetRenderTarget(d, 0, surfaces[k]));
            else {
                IDirect3DVertexBuffer9 *b = buffers[same ? 0 : k];
                void *p;
                OK(b->lpVtbl->Lock(b, 0, 0, &p, D3DLOCK_DISCARD));
                memcpy(p, bytes, BYTES);
                OK(b->lpVtbl->Unlock(b));
                if (!same) OK(d->lpVtbl->SetStreamSource(d, 0, b, 0, 16));
            }
            OK(d->lpVtbl->DrawPrimitive(d, D3DPT_TRIANGLESTRIP, 0, 2));
        }
        OK(d->lpVtbl->EndScene(d));
        OK(done[frame % 2]->lpVtbl->Issue(done[frame % 2], D3DISSUE_END));
        done[frame % 2]->lpVtbl->GetData(done[frame % 2], NULL, 0, D3DGETDATA_FLUSH);
        times[frame] = now() - start;
    }
    qsort(times + WARM, FRAMES - WARM, sizeof times[0], order);
    printf("%.1f\n", times[WARM + (FRAMES - WARM) / 2]);
    return 0;
}
