// Tezhip's Direct3D 9 fixed-function texture operations: MODULATEALPHA_ADDCOLOR,
// MODULATECOLOR_ADDALPHA, MODULATEINVALPHA_ADDCOLOR and MODULATEINVCOLOR_ADDALPHA of a texel (0.6 alpha, green) and
// TEXTUREFACTOR (0.2 grey), as Windows gives them (Wine's texop test values); BUMPENVMAP, whose V8U8 sample (du
// about 0.5) through BUMPENVMAT00 moves stage 1's lookup from a red texel to a blue one; BUMPENVMAPLUMINANCE, which
// also scales stage 1's colour by L x LSCALE + LOFFSET (V8U8's L reads 1).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 4

static uint32_t centre;

static int near(uint32_t got, uint32_t want) {
    for (int shift = 0; shift < 24; shift += 8) {
        int a = (int)((got >> shift) & 0xff), b = (int)((want >> shift) & 0xff);
        if (abs(a - b) > 2) {
            fprintf(stderr, "centre %06x, expected about %06x\n", got, want);
            return 0;
        }
    }
    return 1;
}

static DWORD as_dword(float f) {
    DWORD d;
    memcpy(&d, &f, sizeof d);
    return d;
}

struct vertex { float x, y, z, rhw; float u0, v0, u1, v1; };

static int draw(IDirect3DDevice9 *device) {
    const float l = -0.5f, r = SIZE - 0.5f;
    const struct vertex q[4] = {{l, l, 0.5f, 1, 0.5f, 0.5f, 0.25f, 0.5f}, {r, l, 0.5f, 1, 0.5f, 0.5f, 0.25f, 0.5f},
        {l, r, 0.5f, 1, 0.5f, 0.5f, 0.25f, 0.5f}, {r, r, 0.5f, 1, 0.5f, 0.5f, 0.25f, 0.5f}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    centre = ((const uint32_t *)((const uint8_t *)locked.pBits + locked.Pitch))[1] & 0xffffff;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    return 0;
}

static IDirect3DTexture9 *texture(IDirect3DDevice9 *device, UINT width, D3DFORMAT format, const void *texels, size_t bytes) {
    IDirect3DTexture9 *made = NULL;
    if (device->lpVtbl->CreateTexture(device, width, 1, 1, 0, format, D3DPOOL_MANAGED, &made, NULL) != D3D_OK) return NULL;
    D3DLOCKED_RECT locked;
    if (made->lpVtbl->LockRect(made, 0, &locked, NULL, 0) != D3D_OK) return NULL;
    memcpy(locked.pBits, texels, bytes);
    made->lpVtbl->UnlockRect(made, 0);
    return made;
}

int main(void) {
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DCAPS9 caps;
    EXPECT(d3d->lpVtbl->GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps) == D3D_OK);
    EXPECT(caps.TextureOpCaps & D3DTEXOPCAPS_BUMPENVMAP);
    EXPECT(caps.TextureOpCaps & D3DTEXOPCAPS_MODULATEALPHA_ADDCOLOR);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_V8U8) == D3D_OK);
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = SIZE;
    parameters.BackBufferHeight = SIZE;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_TEX2) == D3D_OK);

    // The modulate-add family of texel (0, 1, 0, 0.6) and TEXTUREFACTOR 0.2.
    const uint32_t texel = 0x9900ff00;
    IDirect3DTexture9 *green = texture(device, 1, D3DFMT_A8R8G8B8, &texel, 4);
    EXPECT(green != NULL);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)green) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_TEXTUREFACTOR, 0xdd333333) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG2, D3DTA_TFACTOR) == D3D_OK);
    const DWORD ops[4] = {D3DTOP_MODULATEALPHA_ADDCOLOR, D3DTOP_MODULATECOLOR_ADDALPHA, D3DTOP_MODULATEINVALPHA_ADDCOLOR, D3DTOP_MODULATEINVCOLOR_ADDALPHA};
    const uint32_t results[4] = {0x1fff1f, 0x99cc99, 0x14ff14, 0xcc99cc};
    for (int k = 0; k < 4; k++) {
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, ops[k]) == D3D_OK);
        if (draw(device)) return 1;
        EXPECT(near(centre, results[k]));
    }

    // Bump mapping: stage 0's V8U8 texel (du 64 / 127, dv 0); stage 1 a red texel at u 0.25 and a blue one past 0.5.
    const uint8_t bump[2] = {64, 0};
    const uint32_t pair[2] = {0xffff0000, 0xff0000ff};
    IDirect3DTexture9 *bumps = texture(device, 1, D3DFMT_V8U8, bump, 2), *colours = texture(device, 2, D3DFMT_A8R8G8B8, pair, 8);
    EXPECT(bumps != NULL && colours != NULL);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)bumps) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 1, (IDirect3DBaseTexture9 *)colours) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_BUMPENVMAP) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 1, D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 1, D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
    // An identity-free matrix leaves the lookup red; BUMPENVMAT00 1 moves it to blue; BUMPENVMAT01 1 alone moves v.
    if (draw(device)) return 1;
    EXPECT(near(centre, 0xff0000));
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_BUMPENVMAT00, as_dword(1)) == D3D_OK);
    if (draw(device)) return 1;
    EXPECT(near(centre, 0x0000ff));
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_BUMPENVMAT00, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_BUMPENVMAT01, as_dword(1)) == D3D_OK);
    if (draw(device)) return 1;
    EXPECT(near(centre, 0xff0000));
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_BUMPENVMAT01, 0) == D3D_OK);
    // With luminance: L 1 x LSCALE 0.5 + LOFFSET 0 halves stage 1's blue.
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_BUMPENVMAT00, as_dword(1)) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_BUMPENVMAPLUMINANCE) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_BUMPENVLSCALE, as_dword(0.5f)) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_BUMPENVLOFFSET, 0) == D3D_OK);
    if (draw(device)) return 1;
    EXPECT(near(centre, 0x000080));
    // A bump mapping stage's alpha operation and result register do nothing: the current alpha stays the vertices' (none: 1), and
    // the temporary register stays 0.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_TEXTUREFACTOR, 0x33333333) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 1, D3DTSS_COLORARG1, D3DTA_CURRENT | D3DTA_ALPHAREPLICATE) == D3D_OK);
    if (draw(device)) return 1;
    EXPECT(near(centre, 0xffffff));
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_RESULTARG, D3DTA_TEMP) == D3D_OK);
    if (draw(device)) return 1;
    EXPECT(near(centre, 0xffffff));
    EXPECT(device->lpVtbl->SetTextureStageState(device, 1, D3DTSS_COLORARG1, D3DTA_TEMP) == D3D_OK);
    if (draw(device)) return 1;
    EXPECT(near(centre, 0x000000));

    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 1, NULL) == D3D_OK);
    green->lpVtbl->Release(green);
    bumps->lpVtbl->Release(bumps);
    colours->lpVtbl->Release(colours);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 texture operations: ok\n");
    return 0;
}
