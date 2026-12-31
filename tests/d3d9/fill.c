// Tezhip's Direct3D 9 fill modes: FILLMODE POINT draws a triangle draw's vertices as
// points (a strip's, an indexed user-pointer list's and a fan's from a vertex buffer: the corners lit, the edges and
// the inside not); WIREFRAME draws the edges, not the inside; SOLID fills; a state block applies FILLMODE.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 16

static uint32_t pixels[SIZE * SIZE];

struct vertex { float x, y, z, rhw; DWORD color; };

// The back buffer read into `pixels`.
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

// The four corners (2, 2) to (13, 13) lit, an edge's middle and the inside not.
static int points_only(int line) {
    if (AT(2, 2) != 0xffffff || AT(13, 2) != 0xffffff || AT(2, 13) != 0xffffff || AT(13, 13) != 0xffffff || AT(7, 2) != 0 || AT(5, 6) != 0) {
        fprintf(stderr, "line %d: corners %06x %06x %06x %06x, edge %06x, inside %06x\n", line, AT(2, 2), AT(13, 2), AT(2, 13), AT(13, 13),
            AT(7, 2), AT(5, 6));
        return 1;
    }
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
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE) == D3D_OK);
    // The quad's corners at pixel centres (2, 2) to (13, 13).
    const struct vertex strip[4] = {{2, 2, 0.5f, 1, 0xffffffff}, {13, 2, 0.5f, 1, 0xffffffff}, {2, 13, 0.5f, 1, 0xffffffff}, {13, 13, 0.5f, 1, 0xffffffff}};
    const struct vertex fan[4] = {{2, 2, 0.5f, 1, 0xffffffff}, {13, 2, 0.5f, 1, 0xffffffff}, {13, 13, 0.5f, 1, 0xffffffff}, {2, 13, 0.5f, 1, 0xffffffff}};
    const WORD list[6] = {0, 1, 2, 2, 1, 3};

    // Point fill: a strip, an indexed user-pointer list, a fan from a vertex buffer.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FILLMODE, D3DFILL_POINT) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, strip, sizeof strip[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    if (read_back(device) || points_only(__LINE__)) return 1;
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawIndexedPrimitiveUP(device, D3DPT_TRIANGLELIST, 0, 4, 2, list, D3DFMT_INDEX16, strip, sizeof strip[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    if (read_back(device) || points_only(__LINE__)) return 1;
    IDirect3DVertexBuffer9 *buffer = NULL;
    void *data = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof fan, 0, 0, D3DPOOL_DEFAULT, &buffer, NULL) == D3D_OK);
    EXPECT(buffer->lpVtbl->Lock(buffer, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, fan, sizeof fan);
    EXPECT(buffer->lpVtbl->Unlock(buffer) == D3D_OK);
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, buffer, 0, sizeof fan[0]) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLEFAN, 0, 2) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    if (read_back(device) || points_only(__LINE__)) return 1;

    // Wireframe: the edges, not the inside; solid: all of it.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FILLMODE, D3DFILL_WIREFRAME) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLEFAN, 0, 2) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    if (read_back(device)) return 1;
    EXPECT(AT(7, 2) == 0xffffff && AT(5, 6) == 0);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FILLMODE, D3DFILL_SOLID) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLEFAN, 0, 2) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    if (read_back(device)) return 1;
    EXPECT(AT(7, 2) == 0xffffff && AT(5, 6) == 0xffffff);

    // A state block applies point fill as SetRenderState does.
    IDirect3DStateBlock9 *block = NULL;
    EXPECT(device->lpVtbl->BeginStateBlock(device) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FILLMODE, D3DFILL_POINT) == D3D_OK);
    EXPECT(device->lpVtbl->EndStateBlock(device, &block) == D3D_OK);
    EXPECT(block->lpVtbl->Apply(block) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLEFAN, 0, 2) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    if (read_back(device) || points_only(__LINE__)) return 1;
    block->lpVtbl->Release(block);

    EXPECT(device->lpVtbl->SetStreamSource(device, 0, NULL, 0, 0) == D3D_OK);
    buffer->lpVtbl->Release(buffer);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 fill modes: ok\n");
    return 0;
}
