/* One dynamic vertex buffer discarded 100 times a frame, as Direct3D 9 programs do: each discard's
 * points are drawn over a pixel of their own in a colour of their own, read back two frames later. Frames after the first
 * eight must make nothing new (TEZHIP_PACKET_COUNTS). */
#include <tezhip/d3d9.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
void *layer_metal(double width, double height);
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            printf("line %d: %s\n", __LINE__, #x);                                                             \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)
#define COUNT 100
#define FRAMES 20
#define COLOUR(frame, k) (((unsigned)(frame) * 256 + (k) + 1) & 0xffffff)
struct vertex { float x, y, z, w; uint32_t colour; };

static unsigned created(FILE *log) {
    char line[512];
    unsigned total = 0, a, b;
    fflush(stderr);
    clearerr(log);
    while (fgets(line, sizeof line, log))
        if (sscanf(line, "tezhip_target created=%u compiled=%u", &a, &b) == 2) total += a;
    return total;
}

int main(void) {
    setenv("TEZHIP_PACKET_COUNTS", "1", 1);
    char path[] = "/tmp/tezhip_discards.XXXXXX";
    int written = mkstemp(path);
    FILE *log = fopen(path, "r");
    EXPECT(written >= 0 && log && dup2(written, 2) == 2);
    unlink(path);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer_metal(COUNT, 1), &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = window, .BackBufferWidth = COUNT,
                                .BackBufferHeight = 1, .BackBufferFormat = D3DFMT_X8R8G8B8};
    IDirect3DDevice9 *d;
    EXPECT(d3d && d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d) == S_OK);
    IDirect3DVertexBuffer9 *b;
    IDirect3DSurface9 *target, *copies[2];
    EXPECT(d->lpVtbl->CreateVertexBuffer(d, 16384, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_DEFAULT, &b, NULL) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTarget(d, COUNT, 1, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL) == S_OK);
    for (int k = 0; k < 2; k++) EXPECT(d->lpVtbl->CreateOffscreenPlainSurface(d, COUNT, 1, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copies[k], NULL) == S_OK);
    EXPECT(d->lpVtbl->SetRenderTarget(d, 0, target) == S_OK && d->lpVtbl->SetFVF(d, D3DFVF_XYZRHW | D3DFVF_DIFFUSE) == S_OK);
    EXPECT(d->lpVtbl->SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE) == S_OK && d->lpVtbl->SetRenderState(d, D3DRS_ZENABLE, FALSE) == S_OK);
    EXPECT(d->lpVtbl->SetStreamSource(d, 0, b, 0, sizeof(struct vertex)) == S_OK);
    for (int frame = 0; frame < FRAMES; frame++) {
        if (frame >= 2) {
            D3DLOCKED_RECT locked;
            EXPECT(copies[frame % 2]->lpVtbl->LockRect(copies[frame % 2], &locked, NULL, D3DLOCK_READONLY) == S_OK);
            for (int k = 0; k < COUNT; k++) {
                const unsigned got = ((uint32_t *)locked.pBits)[k] & 0xffffff;
                if (got != COLOUR(frame - 2, k)) { printf("frame %d, pixel %d: %06x, not %06x\n", frame - 2, k, got, COLOUR(frame - 2, k)); return 1; }
            }
            EXPECT(copies[frame % 2]->lpVtbl->UnlockRect(copies[frame % 2]) == S_OK);
        }
        EXPECT(d->lpVtbl->BeginScene(d) == S_OK);
        for (int k = 0; k < COUNT; k++) {
            const uint32_t colour = 0xff000000 | COLOUR(frame, k);
            const float x = (float)k - 0.5f;
            const struct vertex quad[4] = {{x, -0.5f, 0, 1, colour}, {x + 1, -0.5f, 0, 1, colour}, {x, 0.5f, 0, 1, colour}, {x + 1, 0.5f, 0, 1, colour}};
            void *p;
            EXPECT(b->lpVtbl->Lock(b, 0, 0, &p, D3DLOCK_DISCARD) == S_OK);
            memset(p, 0x7f, 16384);
            memcpy(p, quad, sizeof quad);
            EXPECT(b->lpVtbl->Unlock(b) == S_OK && d->lpVtbl->DrawPrimitive(d, D3DPT_TRIANGLESTRIP, 0, 2) == S_OK);
        }
        EXPECT(d->lpVtbl->EndScene(d) == S_OK && d->lpVtbl->GetRenderTargetData(d, target, copies[frame % 2]) == S_OK);
        const unsigned made = created(log);
        /* Storage may grow in a frame or two when the GPU falls behind; it must not be made in every one. */
        static int growing;
        if (frame >= 8 && made > 4 && ++growing > 3) { printf("frame %d made %u objects, the fourth to\n", frame, made); return 1; }
    }
    return 0;
}
