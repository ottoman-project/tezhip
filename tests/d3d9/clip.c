// Tezhip's Direct3D 9 user clip planes: a vertex shader's planes in clip space, two planes of a
// mask, CLIPPING off disabling them, CLIPPLANEENABLE 0, and fixed function's planes in world space (through View).
// A white quad over a black target: a clipped pixel stays black.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 8

static uint32_t pixels[SIZE * SIZE];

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

#define AT(x, y) pixels[(y) * SIZE + (x)]

struct vertex { float x, y, z; DWORD diffuse; };

// A quad from (x0, -1) to (x1, 1) at depth 0.5.
static int draw(IDirect3DDevice9 *device, float x0, float x1) {
    const struct vertex q[4] = {{x0, -1, 0.5f, 0xffffffff}, {x1, -1, 0.5f, 0xffffffff}, {x0, 1, 0.5f, 0xffffffff}, {x1, 1, 0.5f, 0xffffffff}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return read_back(device);
}

static const DWORD passing_vs[] = {
    0xfffe0101,
    0x0000001f, 0x80000000, 0x900f0000,     // dcl_position v0
    0x0000001f, 0x8000000a, 0x900f0001,     // dcl_color v1
    0x00000001, 0xc00f0000, 0x90e40000,     // mov oPos, v0
    0x00000001, 0xd00f0000, 0x90e40001,     // mov oD0, v1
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
    EXPECT(device->lpVtbl->GetDeviceCaps(device, &caps) == D3D_OK && caps.MaxUserClipPlanes == 8);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE) == D3D_OK);

    // A shader's plane 0 (x >= 0, clip space) keeps the right half.
    IDirect3DVertexShader9 *vs = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, passing_vs, &vs) == D3D_OK);
    // SetVertexShader reads no vtable: a shader whose vtable the program overwrote binds.
    {
        const IDirect3DVertexShader9Vtbl *kept_vtbl = vs->lpVtbl;
        vs->lpVtbl = (const IDirect3DVertexShader9Vtbl *)0xdeadbeef;
        EXPECT(device->lpVtbl->SetVertexShader(device, vs) == D3D_OK);
        vs->lpVtbl = kept_vtbl;
    }
    EXPECT(device->lpVtbl->SetVertexShader(device, vs) == D3D_OK);
    const float right[4] = {1, 0, 0, 0}, top[4] = {0, 1, 0, 0}, above_left[4] = {-1, 1, 0, 0};
    // Any index is taken, those past the last plane (7) folded onto it; plane 6 stays apart.
    {
        const float far_plane[4] = {1, 2, 3, 40}, sixth[4] = {1, 2, 3, 6};
        float got[4] = {0, 0, 0, 0};
        EXPECT(device->lpVtbl->SetClipPlane(device, 6, sixth) == D3D_OK);
        EXPECT(device->lpVtbl->SetClipPlane(device, 40, far_plane) == D3D_OK);
        EXPECT(device->lpVtbl->GetClipPlane(device, 7, got) == D3D_OK && got[3] == 40);
        got[3] = 0;
        EXPECT(device->lpVtbl->GetClipPlane(device, 63, got) == D3D_OK && got[3] == 40);
        EXPECT(device->lpVtbl->GetClipPlane(device, 6, got) == D3D_OK && got[3] == 6);
        const float none[4] = {0, 0, 0, 0};
        EXPECT(device->lpVtbl->SetClipPlane(device, 6, none) == D3D_OK);
        EXPECT(device->lpVtbl->SetClipPlane(device, 7, none) == D3D_OK);
    }
    EXPECT(device->lpVtbl->SetClipPlane(device, 0, right) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE0) == D3D_OK);
    if (draw(device, -1, 1)) return 1;
    EXPECT(AT(1, 4) == 0 && AT(2, 1) == 0 && AT(6, 4) == 0xffffff && AT(5, 6) == 0xffffff);
    // Planes 1 and 3 (y >= 0, y >= x): the top-left triangle of the top half.
    EXPECT(device->lpVtbl->SetClipPlane(device, 1, top) == D3D_OK);
    EXPECT(device->lpVtbl->SetClipPlane(device, 3, above_left) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE1 | D3DCLIPPLANE3) == D3D_OK);
    if (draw(device, -1, 1)) return 1;
    EXPECT(AT(1, 1) == 0xffffff && AT(7, 1) == 0 && AT(1, 6) == 0 && AT(6, 6) == 0);
    // Planes 6 and 7 clip too: x >= 0 as plane 7, with plane 0 still x >= 0 and an all-passing plane 6.
    {
        const float pass[4] = {0, 0, 0, 1};
        EXPECT(device->lpVtbl->SetClipPlane(device, 6, pass) == D3D_OK);
        EXPECT(device->lpVtbl->SetClipPlane(device, 7, right) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE0 << 6 | D3DCLIPPLANE0 << 7) == D3D_OK);
        if (draw(device, -1, 1)) return 1;
        EXPECT(AT(1, 4) == 0 && AT(2, 1) == 0 && AT(6, 4) == 0xffffff && AT(5, 6) == 0xffffff);
    }
    // CLIPPING off disables the planes; so does CLIPPLANEENABLE 0.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CLIPPING, FALSE) == D3D_OK);
    if (draw(device, -1, 1)) return 1;
    EXPECT(AT(1, 1) == 0xffffff && AT(6, 6) == 0xffffff);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CLIPPING, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CLIPPLANEENABLE, 0) == D3D_OK);
    if (draw(device, -1, 1)) return 1;
    EXPECT(AT(1, 1) == 0xffffff && AT(6, 6) == 0xffffff);

    // Fixed function's planes are in world space: View moves x by 0.5, so the quad from world x -1.5 to 0.5 fills
    // the target, and world x >= 0 keeps its right quarter.
    EXPECT(device->lpVtbl->SetVertexShader(device, NULL) == D3D_OK);
    D3DMATRIX view;
    memset(&view, 0, sizeof view);
    view._11 = view._22 = view._33 = view._44 = 1;
    view._41 = 0.5f;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_VIEW, &view) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CLIPPLANEENABLE, D3DCLIPPLANE0) == D3D_OK);
    if (draw(device, -1.5f, 0.5f)) return 1;
    EXPECT(AT(7, 4) == 0xffffff && AT(2, 4) == 0 && AT(4, 4) == 0);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CLIPPLANEENABLE, 0) == D3D_OK);
    if (draw(device, -1.5f, 0.5f)) return 1;
    EXPECT(AT(7, 4) == 0xffffff && AT(2, 4) == 0xffffff);

    vs->lpVtbl->Release(vs);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 clip planes: ok\n");
    return 0;
}
