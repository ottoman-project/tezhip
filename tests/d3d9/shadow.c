// Tezhip's Direct3D 9 depth textures: a D24S8 texture's level as the depth-stencil surface,
// cleared to 0.5, then sampled as a shadow map, the texture coordinate's z compared with LESSEQUAL (0.25 passes:
// white; 0.75 fails: black) through fixed function, a ps_2_0 texld, a ps_1_1 tex and a projected read; a DYNAMIC D24S8
// texture written through its lock and compared the same way; and an INTZ texture read raw, its depth (0.25) in every channel.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 4
#define INTZ ((D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z'))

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

struct vertex { float x, y, z, rhw; float t[4]; };

// A quad over the target whose texture coordinates are `t` everywhere.
static int draw(IDirect3DDevice9 *device, float s, float t, float r, float q) {
    const float l = -0.5f, h = SIZE - 0.5f;
    const struct vertex v[4] = {{l, l, 0.5f, 1, {s, t, r, q}}, {h, l, 0.5f, 1, {s, t, r, q}}, {l, h, 0.5f, 1, {s, t, r, q}}, {h, h, 0.5f, 1, {s, t, r, q}}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]) == D3D_OK);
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

// A depth texture of `format`, its level cleared to `depth` through SetDepthStencilSurface.
static IDirect3DTexture9 *depth_texture(IDirect3DDevice9 *device, D3DFORMAT format, float depth) {
    IDirect3DTexture9 *texture = NULL;
    if (device->lpVtbl->CreateTexture(device, SIZE, SIZE, 1, D3DUSAGE_DEPTHSTENCIL, format, D3DPOOL_DEFAULT, &texture, NULL) != D3D_OK) return NULL;
    IDirect3DSurface9 *level = NULL;
    if (texture->lpVtbl->GetSurfaceLevel(texture, 0, &level) != D3D_OK) return NULL;
    if (device->lpVtbl->SetDepthStencilSurface(device, level) != D3D_OK) return NULL;
    if (device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_ZBUFFER, 0, depth, 0) != D3D_OK) return NULL;
    if (device->lpVtbl->SetDepthStencilSurface(device, NULL) != D3D_OK) return NULL;
    level->lpVtbl->Release(level);
    return texture;
}

static const DWORD texld_ps[] = {0xffff0200, 0x0200001f, 0x80000000, 0xb00f0000, 0x0200001f, 0x90000000, 0xa00f0800,
    0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800, 0x02000001, 0x800f0800, 0x80e40000, 0x0000ffff};
static const DWORD tex_ps[] = {0xffff0101, 0x00000042, 0xb00f0000, 0x00000001, 0x800f0000, 0xb0e40000, 0x0000ffff};

int main(void) {
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, D3DFMT_D24S8) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, INTZ) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_CUBETEXTURE, D3DFMT_D24S8) != D3D_OK);
    // DF24 is not offered (AMD's drivers pair it with FETCH4, which Tezhip does not take).
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE,
        (D3DFORMAT)MAKEFOURCC('D', 'F', '2', '4')) != D3D_OK);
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
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE4(0)) == D3D_OK);
    // Depth textures are DEFAULT's 2D textures.
    IDirect3DTexture9 *refused = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, SIZE, SIZE, 1, D3DUSAGE_DEPTHSTENCIL, D3DFMT_D24S8, D3DPOOL_MANAGED, &refused, NULL) == D3DERR_INVALIDCALL);

    IDirect3DTexture9 *shadow = depth_texture(device, D3DFMT_D24S8, 0.5f);
    EXPECT(shadow != NULL);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)shadow) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
    // Fixed function.
    if (draw(device, 0.5f, 0.5f, 0.25f, 1)) return 1;
    EXPECT(near(centre, 0xffffff));
    if (draw(device, 0.5f, 0.5f, 0.75f, 1)) return 1;
    EXPECT(near(centre, 0x000000));
    // Projected: (1, 1, 0.5, 2) reads (0.5, 0.5) against 0.25; (1, 1, 1.5, 2) against 0.75.
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_PROJECTED) == D3D_OK);
    if (draw(device, 1, 1, 0.5f, 2)) return 1;
    EXPECT(near(centre, 0xffffff));
    if (draw(device, 1, 1, 1.5f, 2)) return 1;
    EXPECT(near(centre, 0x000000));
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE) == D3D_OK);
    // ps_2_0's texld and ps_1_1's tex.
    IDirect3DPixelShader9 *texld = NULL, *tex = NULL;
    EXPECT(device->lpVtbl->CreatePixelShader(device, texld_ps, &texld) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, tex_ps, &tex) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, texld) == D3D_OK);
    if (draw(device, 0.5f, 0.5f, 0.25f, 1)) return 1;
    EXPECT(near(centre, 0xffffff));
    if (draw(device, 0.5f, 0.5f, 0.75f, 1)) return 1;
    EXPECT(near(centre, 0x000000));
    EXPECT(device->lpVtbl->SetPixelShader(device, tex) == D3D_OK);
    if (draw(device, 0.5f, 0.5f, 0.25f, 1)) return 1;
    EXPECT(near(centre, 0xffffff));
    if (draw(device, 0.5f, 0.5f, 0.75f, 1)) return 1;
    EXPECT(near(centre, 0x000000));
    EXPECT(device->lpVtbl->SetPixelShader(device, NULL) == D3D_OK);

    // A DYNAMIC D24S8 texture (sampled, not a depth-stencil surface) locks: its lock holds the depth as Tezhip stores it,
    // 32-bit floats, written here as 0.5 and uploaded at the unlock, then compared as the cleared one is.
    {
        IDirect3DTexture9 *dynamic = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, SIZE, SIZE, 1, D3DUSAGE_DYNAMIC, D3DFMT_D24S8, D3DPOOL_DEFAULT, &dynamic, NULL) == D3D_OK);
        D3DLOCKED_RECT locked;
        EXPECT(dynamic->lpVtbl->LockRect(dynamic, 0, &locked, NULL, D3DLOCK_DISCARD) == D3D_OK && locked.Pitch >= SIZE * 4);
        for (int y = 0; y < SIZE; y++)
            for (int x = 0; x < SIZE; x++) ((float *)((uint8_t *)locked.pBits + y * locked.Pitch))[x] = 0.5f;
        EXPECT(dynamic->lpVtbl->UnlockRect(dynamic, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)dynamic) == D3D_OK);
        if (draw(device, 0.5f, 0.5f, 0.25f, 1)) return 1;
        EXPECT(near(centre, 0xffffff));
        if (draw(device, 0.5f, 0.5f, 0.75f, 1)) return 1;
        EXPECT(near(centre, 0x000000));
        // It is no depth-stencil surface.
        IDirect3DSurface9 *level = NULL;
        EXPECT(dynamic->lpVtbl->GetSurfaceLevel(dynamic, 0, &level) == D3D_OK);
        EXPECT(device->lpVtbl->SetDepthStencilSurface(device, level) == D3DERR_INVALIDCALL);
        level->lpVtbl->Release(level);
        EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
        dynamic->lpVtbl->Release(dynamic);
    }

    // INTZ reads its depth raw.
    IDirect3DTexture9 *intz = depth_texture(device, INTZ, 0.25f);
    EXPECT(intz != NULL);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)intz) == D3D_OK);
    if (draw(device, 0.5f, 0.5f, 0.9f, 1)) return 1;
    EXPECT(near(centre, 0x404040));

    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    texld->lpVtbl->Release(texld);
    tex->lpVtbl->Release(tex);
    shadow->lpVtbl->Release(shadow);
    intz->lpVtbl->Release(intz);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 depth textures: ok\n");
    return 0;
}
