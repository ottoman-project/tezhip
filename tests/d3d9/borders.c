// Tezhip's Direct3D 9 border colours: a texture addressed with D3DTADDRESS_BORDER reads the sampler's
// BORDERCOLOR, snapped to the nearest of transparent black, opaque black and opaque white (the colours
// Metal's samplers have). Every pixel of a quad whose texture coordinates lie outside the texture reads
// the border, blended over a blue clear by its alpha, so each of the three colours gives its own pixel.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 4

static uint32_t centre;

static int draw(IDirect3DDevice9 *device, D3DCOLOR border) {
    // Position, then texture coordinates (2, 2): past the texture, so on the border.
    const float quad[4][5] = {{-1, -1, 0.5f, 2, 2}, {1, -1, 0.5f, 2, 2}, {-1, 1, 0.5f, 2, 2}, {1, 1, 0.5f, 2, 2}};
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_BORDERCOLOR, border) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0x000000ff, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]) == D3D_OK);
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

int main(void) {
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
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
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_TEX1) == D3D_OK);

    // A red 2x2 texture: a read inside it would give red.
    IDirect3DTexture9 *texture = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, NULL) == D3D_OK);
    D3DLOCKED_RECT texels;
    EXPECT(texture->lpVtbl->LockRect(texture, 0, &texels, NULL, 0) == D3D_OK);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++) ((uint32_t *)((uint8_t *)texels.pBits + y * texels.Pitch))[x] = 0xffff0000;
    EXPECT(texture->lpVtbl->UnlockRect(texture, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)texture) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE) == D3D_OK);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_BORDER) == D3D_OK);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_BORDER) == D3D_OK);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT) == D3D_OK);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT) == D3D_OK);

    // Transparent black leaves the blue clear; opaque black and opaque white cover it.
    if (draw(device, 0x00000000)) return 1;
    EXPECT(centre == 0x0000ff);
    if (draw(device, 0xff000000)) return 1;
    EXPECT(centre == 0x000000);
    if (draw(device, 0xffffffff)) return 1;
    EXPECT(centre == 0xffffff);
    // Other colours snap to the nearest: dark grey to opaque black, light grey to opaque white.
    if (draw(device, 0xff303030)) return 1;
    EXPECT(centre == 0x000000);
    if (draw(device, 0xffd0d0d0)) return 1;
    EXPECT(centre == 0xffffff);

    texture->lpVtbl->Release(texture);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 border colours: ok\n");
    return 0;
}
