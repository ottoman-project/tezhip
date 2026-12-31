// Tezhip's Direct3D 9 vertex blending: VERTEXBLEND's weights blend World matrices 0 to 3, the
// last weighted 1 less the others. A small quad moved by WORLDMATRIX(0) to the upper left, (1) the lower left, (2)
// the lower right and (3) the upper right lands where its weights say; a normal turned away by WORLDMATRIX(1) goes
// dark under a light as its weight takes over.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 16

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

// Which of the quadrant centres (upper left, lower left, lower right, upper right) and the target's centre are lit,
// as five bits in that order.
static int lit_spots(void) {
    const int spots[5][2] = {{4, 4}, {4, 12}, {12, 12}, {12, 4}, {8, 8}};
    int bits = 0;
    for (int s = 0; s < 5; s++) if (pixels[spots[s][1] * SIZE + spots[s][0]] != 0) bits |= 1 << s;
    return bits;
}

struct weighted { float x, y, z, w[3]; };

static int draw_weighted(IDirect3DDevice9 *device, float w0, float w1, float w2) {
    const float e = 0.25f;
    const struct weighted q[4] = {{-e, -e, 0.5f, {w0, w1, w2}}, {-e, e, 0.5f, {w0, w1, w2}}, {e, -e, 0.5f, {w0, w1, w2}}, {e, e, 0.5f, {w0, w1, w2}}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return read_back(device);
}

struct normal_vertex { float x, y, z, w; float nx, ny, nz; };

static int draw_normal(IDirect3DDevice9 *device, float w) {
    const struct normal_vertex q[4] = {{-1, -1, 0.5f, w, 0, 0, -1}, {-1, 1, 0.5f, w, 0, 0, -1}, {1, -1, 0.5f, w, 0, 0, -1}, {1, 1, 0.5f, w, 0, 0, -1}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return read_back(device);
}

static D3DMATRIX translation(float x, float y) {
    D3DMATRIX m;
    memset(&m, 0, sizeof m);
    m._11 = m._22 = m._33 = m._44 = 1;
    m._41 = x;
    m._42 = y;
    return m;
}

int main(void) {
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DCAPS9 caps;
    EXPECT(d3d->lpVtbl->GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps) == D3D_OK && caps.MaxVertexBlendMatrices >= 4);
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
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    D3DMATRIX worlds[4] = {translation(-0.5f, 0.5f), translation(-0.5f, -0.5f), translation(0.5f, -0.5f), translation(0.5f, 0.5f)};
    for (int i = 0; i < 4; i++) EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLDMATRIX(i), &worlds[i]) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZB3) == D3D_OK);

    // Without blending, World 0 alone: upper left.
    if (draw_weighted(device, 0, 0, 0)) return 1;
    EXPECT(lit_spots() == 1);
    // Three weights: (0, 0, 0) leaves all to World 3, (1, 0, 0) all to World 0, a quarter each the centre.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_VERTEXBLEND, D3DVBF_3WEIGHTS) == D3D_OK);
    if (draw_weighted(device, 0, 0, 0)) return 1;
    EXPECT(lit_spots() == 8);
    if (draw_weighted(device, 1, 0, 0)) return 1;
    EXPECT(lit_spots() == 1);
    if (draw_weighted(device, 0, 0, 1)) return 1;
    EXPECT(lit_spots() == 4);
    if (draw_weighted(device, 0.25f, 0.25f, 0.25f)) return 1;
    EXPECT(lit_spots() == 16);
    // One weight: World 0 and 1; w0 0 is the lower left, half each between (no quadrant, nor the centre).
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_VERTEXBLEND, D3DVBF_1WEIGHTS) == D3D_OK);
    if (draw_weighted(device, 0, 0.5f, 0.5f)) return 1;
    EXPECT(lit_spots() == 2);
    if (draw_weighted(device, 0.5f, 0, 0)) return 1;
    EXPECT(lit_spots() == 0 && pixels[8 * SIZE + 4] != 0);

    // A normal facing the light through World 0, turned away through World 1 (a half turn about y).
    D3DMATRIX turned;
    memset(&turned, 0, sizeof turned);
    turned._11 = -1;
    turned._22 = 1;
    turned._33 = -1;
    turned._44 = 1;
    D3DMATRIX identity = translation(0, 0);
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLDMATRIX(0), &identity) == D3D_OK);
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLDMATRIX(1), &turned) == D3D_OK);
    D3DMATERIAL9 material;
    memset(&material, 0, sizeof material);
    material.Diffuse.r = material.Diffuse.g = material.Diffuse.b = material.Diffuse.a = 1;
    EXPECT(device->lpVtbl->SetMaterial(device, &material) == D3D_OK);
    D3DLIGHT9 light;
    memset(&light, 0, sizeof light);
    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Diffuse.r = light.Diffuse.g = light.Diffuse.b = light.Diffuse.a = 1;
    light.Direction.z = 1;
    EXPECT(device->lpVtbl->SetLight(device, 0, &light) == D3D_OK);
    EXPECT(device->lpVtbl->LightEnable(device, 0, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZB1 | D3DFVF_NORMAL) == D3D_OK);
    if (draw_normal(device, 1)) return 1;
    EXPECT(pixels[8 * SIZE + 8] == 0xffffff);
    if (draw_normal(device, 0)) return 1;
    EXPECT(pixels[8 * SIZE + 8] == 0x000000);
    // A quarter facing: N = (0, 0, 0.5), turned away (N.L negative), unlit.
    if (draw_normal(device, 0.25f)) return 1;
    EXPECT(pixels[8 * SIZE + 8] == 0x000000);
    // Three quarters facing: N = (0, 0, -0.5), N.L 0.5 without NORMALIZENORMALS, 1 with.
    if (draw_normal(device, 0.75f)) return 1;
    {
        int g = (int)((pixels[8 * SIZE + 8] >> 8) & 0xff);
        EXPECT(g >= 0x7e && g <= 0x81);
    }
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_NORMALIZENORMALS, TRUE) == D3D_OK);
    if (draw_normal(device, 0.75f)) return 1;
    EXPECT(pixels[8 * SIZE + 8] == 0xffffff);

    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 vertex blending: ok\n");
    return 0;
}
