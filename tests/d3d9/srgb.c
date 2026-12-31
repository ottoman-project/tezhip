// Tezhip's Direct3D 9 sRGB: SRGBWRITEENABLE renders, and clears, through the target's sRGB view
// (linear 0x7f is stored as sRGB 0xbc); SRGBTEXTURE samples through the texture's (sRGB 0xbc reads as linear 0x7f);
// both off leave values as they are.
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

static int read_centre(IDirect3DDevice9 *device) {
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

// Whether every channel of the centre is `value`, within 1.
static int grey(int value) {
    for (int c = 0; c < 3; c++) {
        int got = (int)((centre >> (8 * c)) & 0xff);
        if (abs(got - value) > 1) {
            fprintf(stderr, "centre %06x, expected about %02x%02x%02x\n", centre, value, value, value);
            return 0;
        }
    }
    return 1;
}

struct vertex { float x, y, z, rhw; DWORD diffuse; float u, v; };

static int quad(IDirect3DDevice9 *device, DWORD colour) {
    const float l = -0.5f, r = SIZE - 0.5f;
    const struct vertex q[4] = {{l, l, 0.5f, 1, colour, 0, 0}, {r, l, 0.5f, 1, colour, 1, 0}, {l, r, 0.5f, 1, colour, 0, 1}, {r, r, 0.5f, 1, colour, 1, 1}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return read_centre(device);
}

int main(void) {
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    // sRGB writes are asked of a surface with RENDERTARGET; without it, refused (Windows). Textures answer without it.
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_QUERY_SRGBWRITE, D3DRTYPE_TEXTURE, D3DFMT_X8R8G8B8) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_SRGBWRITE, D3DRTYPE_SURFACE, D3DFMT_X8R8G8B8) == D3D_OK);
    EXPECT(FAILED(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_QUERY_SRGBWRITE, D3DRTYPE_SURFACE, D3DFMT_X8R8G8B8)));
    // An unknown adapter format and buffer resource kinds are refused calls; D32 is not offered, nor matched.
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_UNKNOWN, 0, D3DRTYPE_TEXTURE, D3DFMT_A8R8G8B8) == D3DERR_INVALIDCALL);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_REF, D3DFMT_UNKNOWN, 0, D3DRTYPE_SURFACE, D3DFMT_A8R8G8B8) == D3DERR_INVALIDCALL);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_VERTEXBUFFER, D3DFMT_VERTEXDATA) == D3DERR_INVALIDCALL);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_INDEXBUFFER, D3DFMT_INDEX16) == D3DERR_INVALIDCALL);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D32) == D3DERR_NOTAVAILABLE);
    EXPECT(FAILED(d3d->lpVtbl->CheckDepthStencilMatch(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, D3DFMT_D32)));
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_QUERY_SRGBREAD, D3DRTYPE_TEXTURE, D3DFMT_A8R8G8B8) == D3D_OK);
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
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1) == D3D_OK);

    // Clears and draws store linear 0x7f as sRGB 0xbc with SRGBWRITEENABLE, and as they are without.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SRGBWRITEENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff7f7f7f, 1, 0) == D3D_OK);
    if (read_centre(device)) return 1;
    EXPECT(grey(0xbc));
    if (quad(device, 0xff7f7f7f)) return 1;
    EXPECT(grey(0xbc));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SRGBWRITEENABLE, FALSE) == D3D_OK);
    if (quad(device, 0xff7f7f7f)) return 1;
    EXPECT(grey(0x7f));

    // A texture of sRGB 0xbc reads as linear 0x7f with SRGBTEXTURE, as 0xbc without.
    IDirect3DTexture9 *texture = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, NULL) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(texture->lpVtbl->LockRect(texture, 0, &locked, NULL, 0) == D3D_OK);
    *(uint32_t *)locked.pBits = 0xffbcbcbc;
    EXPECT(texture->lpVtbl->UnlockRect(texture, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)texture) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_SRGBTEXTURE, TRUE) == D3D_OK);
    if (quad(device, 0xffffffff)) return 1;
    EXPECT(grey(0x7f));
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_SRGBTEXTURE, FALSE) == D3D_OK);
    if (quad(device, 0xffffffff)) return 1;
    EXPECT(grey(0xbc));
    // Both: read linear, written back as sRGB, so unchanged.
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_SRGBTEXTURE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SRGBWRITEENABLE, TRUE) == D3D_OK);
    if (quad(device, 0xffffffff)) return 1;
    EXPECT(grey(0xbc));
    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    texture->lpVtbl->Release(texture);

    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 sRGB: ok\n");
    return 0;
}
