// Tezhip's Direct3D 9 multisampling: 2 and 4 samples (NONMASKABLE's two quality levels) for the
// formats that render and the depth formats; a 4-sample back buffer whose triangle's diagonal edge resolves to
// values between black and white through StretchRect, and presents; a multisampled render target filled whole and
// resolved, its locks and rectangle fills refused; a depth surface of other samples than the target's is ignored;
// a multisampled depth surface resolved through StretchRect; MULTISAMPLEMASK leaving half the samples of a 4-sample target;
// StretchRect scaled into multisampled surfaces, the program's state kept.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 8

static uint32_t pixels[SIZE * SIZE];

// `surface` resolved (or copied) into a single-sampled render target, read back.
static int read_resolved(IDirect3DDevice9 *device, IDirect3DSurface9 *surface, int multisampled) {
    IDirect3DSurface9 *single = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->CreateRenderTarget(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &single, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->StretchRect(device, surface, NULL, single, NULL, D3DTEXF_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    // A multisampled surface does not read back.
    if (multisampled) EXPECT(device->lpVtbl->GetRenderTargetData(device, surface, copy) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, single, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++) pixels[y * SIZE + x] = ((const uint32_t *)((const uint8_t *)locked.pBits + y * locked.Pitch))[x] & 0xffffff;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    single->lpVtbl->Release(single);
    return 0;
}

struct vertex { float x, y, z, rhw; DWORD color; };

// The lower left half of the target in white, its edge the diagonal through pixel centres.
static int draw_half(IDirect3DDevice9 *device) {
    const float l = -0.5f, r = SIZE - 0.5f;
    const struct vertex v[3] = {{l, l, 0.5f, 1, 0xffffffff}, {r, r, 0.5f, 1, 0xffffffff}, {l, r, 0.5f, 1, 0xffffffff}};
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLELIST, 1, v, sizeof v[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return 0;
}

// A white quad over the target at depth `z`.
static int draw_quad(IDirect3DDevice9 *device, float z) {
    const float l = -0.5f, r = SIZE - 0.5f;
    const struct vertex v[4] = {{l, l, z, 1, 0xffffffff}, {r, l, z, 1, 0xffffffff}, {l, r, z, 1, 0xffffffff}, {r, r, z, 1, 0xffffffff}};
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return 0;
}

static D3DPRESENT_PARAMETERS parameters_for(HWND window, D3DMULTISAMPLE_TYPE samples) {
    D3DPRESENT_PARAMETERS p;
    memset(&p, 0, sizeof p);
    p.Windowed = TRUE;
    p.SwapEffect = D3DSWAPEFFECT_DISCARD;
    p.hDeviceWindow = window;
    p.BackBufferWidth = SIZE;
    p.BackBufferHeight = SIZE;
    p.BackBufferFormat = D3DFMT_X8R8G8B8;
    p.MultiSampleType = samples;
    p.EnableAutoDepthStencil = TRUE;
    p.AutoDepthStencilFormat = D3DFMT_D24S8;
    return p;
}

int main(void) {
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    DWORD levels = 0;
    EXPECT(d3d->lpVtbl->CheckDeviceMultiSampleType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE, D3DMULTISAMPLE_4_SAMPLES, &levels) == D3D_OK && levels == 1);
    EXPECT(d3d->lpVtbl->CheckDeviceMultiSampleType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE, D3DMULTISAMPLE_NONMASKABLE, &levels) == D3D_OK && levels == 2);
    EXPECT(d3d->lpVtbl->CheckDeviceMultiSampleType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_D24S8, TRUE, D3DMULTISAMPLE_2_SAMPLES, &levels) == D3D_OK);
    // No multisampling answers any format but UNKNOWN; another count is not available, its levels 1 all the same.
    EXPECT(d3d->lpVtbl->CheckDeviceMultiSampleType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_UNKNOWN, TRUE, D3DMULTISAMPLE_NONE, NULL) == D3DERR_INVALIDCALL);
    EXPECT(d3d->lpVtbl->CheckDeviceMultiSampleType(d3d, 0, D3DDEVTYPE_HAL, (D3DFORMAT)65536, TRUE, D3DMULTISAMPLE_NONE, NULL) == D3D_OK);
    levels = 0;
    EXPECT(d3d->lpVtbl->CheckDeviceMultiSampleType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE, D3DMULTISAMPLE_15_SAMPLES, &levels) == D3DERR_NOTAVAILABLE &&
        levels == 1);
    EXPECT(d3d->lpVtbl->CheckDeviceMultiSampleType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE, D3DMULTISAMPLE_8_SAMPLES, NULL) == D3DERR_NOTAVAILABLE);
    EXPECT(d3d->lpVtbl->CheckDeviceMultiSampleType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_L8, TRUE, D3DMULTISAMPLE_4_SAMPLES, NULL) == D3DERR_NOTAVAILABLE);

    // A 4-sample back buffer (and auto depth): the triangle's edge pixels resolve between black and white.
    D3DPRESENT_PARAMETERS parameters = parameters_for(window, D3DMULTISAMPLE_4_SAMPLES);
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1, 0) == D3D_OK);
    if (draw_half(device)) return 1;
    IDirect3DSurface9 *back = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(back->lpVtbl->LockRect(back, &locked, NULL, D3DLOCK_READONLY) == D3DERR_INVALIDCALL);
    if (read_resolved(device, back, 1)) return 1;
    EXPECT(pixels[(SIZE - 1) * SIZE + 0] == 0xffffff && pixels[0 * SIZE + (SIZE - 1)] == 0x000000);
    int between = 0;
    for (int k = 0; k < SIZE; k++) {
        int g = (int)((pixels[k * SIZE + k] >> 8) & 0xff);
        if (g > 0x10 && g < 0xf0) between++;
    }
    EXPECT(between >= SIZE / 2);
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3D_OK);
    back->lpVtbl->Release(back);
    EXPECT(device->lpVtbl->Release(device) == 0);

    // Multisampled back buffers want DISCARD.
    parameters = parameters_for(window, D3DMULTISAMPLE_4_SAMPLES);
    parameters.SwapEffect = D3DSWAPEFFECT_COPY;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3DERR_INVALIDCALL);

    // A single-sampled device: a NONMASKABLE render target filled whole and resolved; no locks, no rectangle fills.
    parameters = parameters_for(window, D3DMULTISAMPLE_NONE);
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE) == D3D_OK);
    IDirect3DSurface9 *multi = NULL;
    EXPECT(device->lpVtbl->CreateRenderTarget(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONMASKABLE, 2, FALSE, &multi, NULL) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->CreateRenderTarget(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONMASKABLE, 1, FALSE, &multi, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->ColorFill(device, multi, NULL, 0xff336699) == D3D_OK);
    RECT part = {0, 0, 2, 2};
    EXPECT(device->lpVtbl->ColorFill(device, multi, &part, 0xff000000) == D3DERR_INVALIDCALL);
    if (read_resolved(device, multi, 1)) return 1;
    EXPECT(pixels[3 * SIZE + 3] == 0x336699);
    // A 4-sample depth surface beside the single-sampled back buffer is ignored: the draw goes on without depth.
    IDirect3DSurface9 *multi_depth = NULL, *original = NULL;
    EXPECT(device->lpVtbl->GetDepthStencilSurface(device, &original) == D3D_OK);
    EXPECT(device->lpVtbl->CreateDepthStencilSurface(device, SIZE, SIZE, D3DFMT_D24S8, D3DMULTISAMPLE_4_SAMPLES, 0, FALSE, &multi_depth, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetDepthStencilSurface(device, multi_depth) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1, 0) == D3D_OK);
    if (draw_half(device)) return 1;
    EXPECT(device->lpVtbl->SetDepthStencilSurface(device, original) == D3D_OK);
    back = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    if (read_resolved(device, back, 0)) return 1;
    EXPECT(pixels[(SIZE - 1) * SIZE + 0] == 0xffffff && pixels[0 * SIZE + (SIZE - 1)] == 0x0000ff);
    // The 4-sample depth surface cleared to 0.25 beside the 4-sample target, resolved into the single-sampled one:
    // a quad at z 0.5 then fails LESS against it, one at 0.125 passes.
    EXPECT(device->lpVtbl->SetRenderTarget(device, 0, multi) == D3D_OK);
    EXPECT(device->lpVtbl->SetDepthStencilSurface(device, multi_depth) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 0.25f, 0) == D3D_OK);
    EXPECT(device->lpVtbl->StretchRect(device, multi_depth, NULL, original, NULL, D3DTEXF_POINT) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderTarget(device, 0, back) == D3D_OK);
    EXPECT(device->lpVtbl->SetDepthStencilSurface(device, original) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_LESS) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZWRITEENABLE, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1, 0) == D3D_OK);
    if (draw_quad(device, 0.5f)) return 1;
    if (read_resolved(device, back, 0)) return 1;
    EXPECT(pixels[3 * SIZE + 3] == 0x0000ff);
    if (draw_quad(device, 0.125f)) return 1;
    if (read_resolved(device, back, 0)) return 1;
    EXPECT(pixels[3 * SIZE + 3] == 0xffffff);
    // MULTISAMPLEMASK: a white quad on a 4-sample target writes two samples of four with mask 0x3, resolving to half
    // white; with every sample, white.
    {
        IDirect3DSurface9 *four = NULL;
        EXPECT(device->lpVtbl->CreateRenderTarget(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_4_SAMPLES, 0, FALSE, &four, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderTarget(device, 0, four) == D3D_OK);
        EXPECT(device->lpVtbl->SetDepthStencilSurface(device, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_MULTISAMPLEMASK, 0x3) == D3D_OK);
        if (draw_quad(device, 0.5f)) return 1;
        if (read_resolved(device, four, 1)) return 1;
        for (int shift = 0; shift < 24; shift += 8) {
            const uint32_t channel = (pixels[3 * SIZE + 3] >> shift) & 0xff;
            if (channel < 0x7e || channel > 0x81) { fprintf(stderr, "masked pixel %06x, expected about 7f7f7f\n", pixels[3 * SIZE + 3]); return 1; }
        }
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_MULTISAMPLEMASK, 0xffffffff) == D3D_OK);
        if (draw_quad(device, 0.5f)) return 1;
        if (read_resolved(device, four, 1)) return 1;
        EXPECT(pixels[3 * SIZE + 3] == 0xffffff);
        EXPECT(device->lpVtbl->SetRenderTarget(device, 0, back) == D3D_OK);
        EXPECT(device->lpVtbl->SetDepthStencilSurface(device, original) == D3D_OK);
        four->lpVtbl->Release(four);
    }
    // StretchRect into multisampled surfaces, scaled (Windows draws it): a red and blue single-sampled surface into a
    // quarter of a green 4-sample one, then that quarter into a whole 2-sample one; the program's viewport, render
    // target and FVF stay, and its next draw draws with them.
    {
        IDirect3DSurface9 *single = NULL, *four = NULL, *two = NULL, *bound = NULL;
        EXPECT(device->lpVtbl->CreateRenderTarget(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &single, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->CreateRenderTarget(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_4_SAMPLES, 0, FALSE, &four, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->CreateRenderTarget(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_2_SAMPLES, 0, FALSE, &two, NULL) == D3D_OK);
        RECT right = {SIZE / 2, 0, SIZE, SIZE}, quarter = {0, 0, SIZE / 2, SIZE / 2};
        EXPECT(device->lpVtbl->ColorFill(device, single, NULL, 0xffff0000) == D3D_OK);
        EXPECT(device->lpVtbl->ColorFill(device, single, &right, 0xff0000ff) == D3D_OK);
        EXPECT(device->lpVtbl->ColorFill(device, four, NULL, 0xff00ff00) == D3D_OK);
        D3DVIEWPORT9 viewport = {1, 1, 4, 4, 0, 1}, after;
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetViewport(device, &viewport) == D3D_OK);
        // An occlusion query building counts none of the blit's samples.
        IDirect3DQuery9 *query = NULL;
        DWORD samples = 1;
        EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_OCCLUSION, &query) == D3D_OK);
        EXPECT(query->lpVtbl->Issue(query, D3DISSUE_BEGIN) == D3D_OK);
        EXPECT(device->lpVtbl->StretchRect(device, single, NULL, four, &quarter, D3DTEXF_POINT) == D3D_OK);
        EXPECT(query->lpVtbl->Issue(query, D3DISSUE_END) == D3D_OK);
        while (query->lpVtbl->GetData(query, &samples, sizeof samples, D3DGETDATA_FLUSH) == S_FALSE) {}
        if (samples != 0) { fprintf(stderr, "occlusion query counted %u samples\n", (unsigned)samples); return 1; }
        query->lpVtbl->Release(query);
        if (read_resolved(device, four, 1)) return 1;
        EXPECT(pixels[0] == 0xff0000 && pixels[SIZE / 2 - 1] == 0x0000ff && pixels[(SIZE / 2 - 1) * SIZE] == 0xff0000);
        EXPECT(pixels[SIZE / 2] == 0x00ff00 && pixels[(SIZE / 2) * SIZE] == 0x00ff00 && pixels[SIZE * SIZE - 1] == 0x00ff00);
        EXPECT(device->lpVtbl->StretchRect(device, four, &quarter, two, NULL, D3DTEXF_POINT) == D3D_OK);
        if (read_resolved(device, two, 1)) return 1;
        EXPECT(pixels[0] == 0xff0000 && pixels[SIZE - 1] == 0x0000ff && pixels[(SIZE - 1) * SIZE] == 0xff0000 && pixels[SIZE * SIZE - 1] == 0x0000ff);
        EXPECT(device->lpVtbl->GetViewport(device, &after) == D3D_OK && memcmp(&after, &viewport, sizeof viewport) == 0);
        EXPECT(device->lpVtbl->GetRenderTarget(device, 0, &bound) == D3D_OK && bound == back);
        bound->lpVtbl->Release(bound);
        DWORD fvf = 0;
        EXPECT(device->lpVtbl->GetFVF(device, &fvf) == D3D_OK && fvf == (D3DFVF_XYZRHW | D3DFVF_DIFFUSE));
        // Clear and the draw keep to the viewport the program set.
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1, 0) == D3D_OK);
        if (read_resolved(device, back, 0)) return 1;
        EXPECT(pixels[2 * SIZE + 2] == 0x0000ff && pixels[6 * SIZE + 6] == 0x000000);
        if (draw_quad(device, 0.125f)) return 1;
        if (read_resolved(device, back, 0)) return 1;
        EXPECT(pixels[2 * SIZE + 2] == 0xffffff && pixels[6 * SIZE + 6] == 0x000000);
        two->lpVtbl->Release(two);
        four->lpVtbl->Release(four);
        single->lpVtbl->Release(single);
    }
    back->lpVtbl->Release(back);
    original->lpVtbl->Release(original);
    multi_depth->lpVtbl->Release(multi_depth);
    multi->lpVtbl->Release(multi);
    EXPECT(device->lpVtbl->Release(device) == 0);

    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 multisampling: ok\n");
    return 0;
}
