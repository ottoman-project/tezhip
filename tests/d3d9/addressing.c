// Tezhip's Direct3D 9 vertex shader address registers: vs_1_1's mov to a0 floors, vs_2_0's mova
// rounds to nearest, and c[a0.x + n] reads a row def gave as def's literal (here c0 to c6, each its own colour),
// the input c7.x set by SetVertexShaderConstantF.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 4

static uint32_t centre;

static int draw(IDirect3DDevice9 *device, float input) {
    const float quad[4][3] = {{-1, -1, 0.5f}, {1, -1, 0.5f}, {-1, 1, 0.5f}, {1, 1, 0.5f}};
    const float row[4] = {input, 0, 0, 0};
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 7, row, 1) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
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

// c0 to c6 defined as colours (red, yellow, green, cyan, blue, magenta, white), then the address load and the read.
#define DEFS(token) \
    token | 0x51, 0xa00f0000, 0x3f800000, 0, 0, 0x3f800000, \
    token | 0x51, 0xa00f0001, 0x3f800000, 0x3f800000, 0, 0x3f800000, \
    token | 0x51, 0xa00f0002, 0, 0x3f800000, 0, 0x3f800000, \
    token | 0x51, 0xa00f0003, 0, 0x3f800000, 0x3f800000, 0x3f800000, \
    token | 0x51, 0xa00f0004, 0, 0, 0x3f800000, 0x3f800000, \
    token | 0x51, 0xa00f0005, 0x3f800000, 0, 0x3f800000, 0x3f800000, \
    token | 0x51, 0xa00f0006, 0x3f800000, 0x3f800000, 0x3f800000, 0x3f800000
static const DWORD mov_vs[] = {
    0xfffe0101,
    0x0000001f, 0x80000000, 0x900f0000,     // dcl_position v0
    DEFS(0x00000000),
    0x00000001, 0xb0010000, 0xa0000007,     // mov a0.x, c7.x
    0x00000001, 0xd00f0000, 0xa0e42003,     // mov oD0, c[a0.x + 3]
    0x00000001, 0xc00f0000, 0x90e40000,     // mov oPos, v0
    0x0000ffff,
};
static const DWORD mova_vs[] = {
    0xfffe0200,
    0x0200001f, 0x80000000, 0x900f0000,     // dcl_position v0
    DEFS(0x05000000),
    0x0200002e, 0xb0010000, 0xa0000007,     // mova a0.x, c7.x
    0x03000001, 0xd00f0000, 0xa0e42003, 0xb0000000,     // mov oD0, c[a0.x + 3]
    0x02000001, 0xc00f0000, 0x90e40000,     // mov oPos, v0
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
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ) == D3D_OK);
    const uint32_t colours[7] = {0xff0000, 0xffff00, 0x00ff00, 0x00ffff, 0x0000ff, 0xff00ff, 0xffffff};
    const float inputs[6] = {-2.4f, -1.6f, -0.4f, 0.4f, 1.6f, 2.4f};
    // vs_1_1 floors: -3, -2, -1, 0, 1, 2; vs_2_0's mova rounds: -2, -2, 0, 0, 2, 2.
    const int floored[6] = {-3, -2, -1, 0, 1, 2}, rounded[6] = {-2, -2, 0, 0, 2, 2};
    IDirect3DVertexShader9 *mov = NULL, *mova = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, mov_vs, &mov) == D3D_OK);
    EXPECT(device->lpVtbl->CreateVertexShader(device, mova_vs, &mova) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, mov) == D3D_OK);
    for (int i = 0; i < 6; i++) {
        if (draw(device, inputs[i])) return 1;
        EXPECT(centre == colours[floored[i] + 3]);
    }
    EXPECT(device->lpVtbl->SetVertexShader(device, mova) == D3D_OK);
    for (int i = 0; i < 6; i++) {
        if (draw(device, inputs[i])) return 1;
        EXPECT(centre == colours[rounded[i] + 3]);
    }
    mov->lpVtbl->Release(mov);
    mova->lpVtbl->Release(mova);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 address registers: ok\n");
    return 0;
}
