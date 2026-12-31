// Tezhip's Direct3D 9 points: POINTSIZE for a vertex shader that writes no size, clamped by
// POINTSIZE_MAX; a shader's oPts; fixed function's POINTSIZE, PSIZE per vertex and POINTSCALEENABLE; point sprites
// replacing texture coordinates with the point's own (0 to 1 across it). One point at the centre of a 16x16 target:
// a size-n point covers the n pixels around x = 8.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 16

static uint32_t pixels[SIZE * SIZE];
#define AT(x, y) pixels[(y) * SIZE + (x)]

static DWORD as_dword(float f) { DWORD d; memcpy(&d, &f, 4); return d; }

static int read_back(IDirect3DDevice9 *device) {
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++) pixels[y * SIZE + x] = ((const uint32_t *)((const uint8_t *)locked.pBits + y * locked.Pitch))[x] & 0xffffff;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    return 0;
}

// The point drawn covers columns [8 - n/2, 8 + n/2) of row 8 and no more.
static int covers(int n) {
    for (int x = 0; x < SIZE; x++) {
        int inside = x >= 8 - n / 2 && x < 8 + n / 2;
        if ((AT(x, 8) != 0) != inside) {
            fprintf(stderr, "size %d: column %d is %06x; row 8:", n, x, AT(x, 8)); for (int k = 0; k < SIZE; k++) fprintf(stderr, " %06x", AT(k, 8)); fprintf(stderr, "\n");
            return 0;
        }
    }
    return 1;
}

struct vertex { float x, y, z; DWORD diffuse; };
struct sized_vertex { float x, y, z, size; DWORD diffuse; };
struct textured_vertex { float x, y, z; DWORD diffuse; float u, v; };

static int begin(IDirect3DDevice9 *device) {
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    return 0;
}
static int end(IDirect3DDevice9 *device) {
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return read_back(device);
}

static int point(IDirect3DDevice9 *device) {
    const struct vertex v = {0, 0, 0.5f, 0xffffffff};
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE) == D3D_OK);
    if (begin(device)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_POINTLIST, 1, &v, sizeof v) == D3D_OK);
    return end(device);
}

static const DWORD passing_vs[] = {
    0xfffe0101,
    0x0000001f, 0x80000000, 0x900f0000,     // dcl_position v0
    0x0000001f, 0x8000000a, 0x900f0001,     // dcl_color v1
    0x00000001, 0xc00f0000, 0x90e40000,     // mov oPos, v0
    0x00000001, 0xd00f0000, 0x90e40001,     // mov oD0, v1
    0x0000ffff,
};
// The same, writing oPts 6.
static const DWORD sizing_vs[] = {
    0xfffe0101,
    0x0000001f, 0x80000000, 0x900f0000,                             // dcl_position v0
    0x0000001f, 0x8000000a, 0x900f0001,                             // dcl_color v1
    0x00000051, 0xa00f0000, 0x40c00000, 0, 0, 0,                    // def c0, 6, 0, 0, 0
    0x00000001, 0xc00f0000, 0x90e40000,                             // mov oPos, v0
    0x00000001, 0xd00f0000, 0x90e40001,                             // mov oD0, v1
    0x00000001, 0xc0010002, 0xa0000000,                             // mov oPts.x, c0.x
    0x0000ffff,
};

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
    D3DCAPS9 caps;
    EXPECT(device->lpVtbl->GetDeviceCaps(device, &caps) == D3D_OK && caps.MaxPointSize >= 64);
    DWORD value = 0;
    EXPECT(device->lpVtbl->GetRenderState(device, D3DRS_POINTSIZE_MAX, &value) == D3D_OK && value == as_dword(caps.MaxPointSize));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);

    // A shader writing no size: POINTSIZE (4), then clamped by POINTSIZE_MAX (2).
    IDirect3DVertexShader9 *passing = NULL, *sizing = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, passing_vs, &passing) == D3D_OK);
    EXPECT(device->lpVtbl->CreateVertexShader(device, sizing_vs, &sizing) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, passing) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE, as_dword(4)) == D3D_OK);
    if (point(device)) return 1;
    EXPECT(covers(4));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE_MAX, as_dword(2)) == D3D_OK);
    if (point(device)) return 1;
    EXPECT(covers(2));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE_MAX, as_dword(64)) == D3D_OK);
    // Within one pass, POINTSIZE set before a triangle (whose pipeline reads no point words, so they are not pushed)
    // reaches the next point list's pipeline (resolve_vertex marks the point words with the flags): a point of 4, POINTSIZE 6, a triangle in the
    // corner, the point again, 6 wide.
    {
        const struct vertex v = {0, 0, 0.5f, 0xffffffff};
        const struct vertex corner[3] = {{-1, 1, 0.5f, 0xffffffff}, {-0.9f, 1, 0.5f, 0xffffffff}, {-1, 0.9f, 0.5f, 0xffffffff}};
        EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE) == D3D_OK);
        if (begin(device)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_POINTLIST, 1, &v, sizeof v) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE, as_dword(6)) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLELIST, 1, corner, sizeof corner[0]) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_POINTLIST, 1, &v, sizeof v) == D3D_OK);
        if (end(device)) return 1;
        EXPECT(covers(6));
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE, as_dword(4)) == D3D_OK);
    }
    // A point of size 0 (POINTSIZE and POINTSIZE_MIN 0) draws nothing.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE_MIN, 0) == D3D_OK);
    if (point(device)) return 1;
    EXPECT(covers(0));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE, as_dword(4)) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE_MIN, as_dword(1)) == D3D_OK);
    // A declaration reading a stream no buffer is bound to still draws (the stream reads zeros): here a PSIZE in
    // stream 1 the shader does not read, so POINTSIZE (4) holds.
    {
        static const D3DVERTEXELEMENT9 elements[] = {{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
            {0, 12, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
            {1, 0, D3DDECLTYPE_FLOAT1, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_PSIZE, 0}, D3DDECL_END()};
        IDirect3DVertexDeclaration9 *declaration = NULL;
        EXPECT(device->lpVtbl->CreateVertexDeclaration(device, elements, &declaration) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexDeclaration(device, declaration) == D3D_OK);
        const struct vertex v = {0, 0, 0.5f, 0xffffffff};
        if (begin(device)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_POINTLIST, 1, &v, sizeof v) == D3D_OK);
        if (end(device)) return 1;
        EXPECT(covers(4));
        declaration->lpVtbl->Release(declaration);
    }
    // A shader's oPts (6), raised by POINTSIZE_MIN (8).
    EXPECT(device->lpVtbl->SetVertexShader(device, sizing) == D3D_OK);
    if (point(device)) return 1;
    EXPECT(covers(6));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE_MIN, as_dword(8)) == D3D_OK);
    if (point(device)) return 1;
    EXPECT(covers(8));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE_MIN, as_dword(1)) == D3D_OK);

    // Fixed function: POINTSIZE (4); a PSIZE per vertex (8); POINTSCALEENABLE with A 1 (the viewport's 16 x 0.25).
    EXPECT(device->lpVtbl->SetVertexShader(device, NULL) == D3D_OK);
    if (point(device)) return 1;
    EXPECT(covers(4));
    const struct sized_vertex sized = {0, 0, 0.5f, 8, 0xffffffff};
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_PSIZE | D3DFVF_DIFFUSE) == D3D_OK);
    if (begin(device)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_POINTLIST, 1, &sized, sizeof sized) == D3D_OK);
    if (end(device)) return 1;
    EXPECT(covers(8));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSCALEENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSCALE_A, as_dword(1)) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSCALE_B, as_dword(0)) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSCALE_C, as_dword(0)) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE, as_dword(0.25f)) == D3D_OK);
    if (point(device)) return 1;
    EXPECT(covers(4));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSCALEENABLE, FALSE) == D3D_OK);

    // Point sprites: a 2x2 texture (red, green over blue, white) on an 8-pixel point with texture coordinates
    // (0, 0): off, the point reads texel (0, 0); on, its quarters read the four texels.
    IDirect3DTexture9 *texture = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &texture, NULL) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(texture->lpVtbl->LockRect(texture, 0, &locked, NULL, 0) == D3D_OK);
    ((uint32_t *)locked.pBits)[0] = 0xffff0000;
    ((uint32_t *)locked.pBits)[1] = 0xff00ff00;
    ((uint32_t *)((uint8_t *)locked.pBits + locked.Pitch))[0] = 0xff0000ff;
    ((uint32_t *)((uint8_t *)locked.pBits + locked.Pitch))[1] = 0xffffffff;
    EXPECT(texture->lpVtbl->UnlockRect(texture, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)texture) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSIZE, as_dword(8)) == D3D_OK);
    const struct textured_vertex textured = {0, 0, 0.5f, 0xffffffff, 0, 0};
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1) == D3D_OK);
    if (begin(device)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_POINTLIST, 1, &textured, sizeof textured) == D3D_OK);
    if (end(device)) return 1;
    EXPECT(AT(5, 5) == 0xff0000 && AT(10, 5) == 0xff0000 && AT(5, 10) == 0xff0000 && AT(10, 10) == 0xff0000);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSPRITEENABLE, TRUE) == D3D_OK);
    if (begin(device)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_POINTLIST, 1, &textured, sizeof textured) == D3D_OK);
    if (end(device)) return 1;
    EXPECT(AT(5, 5) == 0xff0000 && AT(10, 5) == 0x00ff00 && AT(5, 10) == 0x0000ff && AT(10, 10) == 0xffffff);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_POINTSPRITEENABLE, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    texture->lpVtbl->Release(texture);

    passing->lpVtbl->Release(passing);
    sizing->lpVtbl->Release(sizing);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 points: ok\n");
    return 0;
}
