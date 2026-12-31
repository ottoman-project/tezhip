// Tezhip's Direct3D 9 vertex inputs given as integers read as floats: a vs_1_1 shader reads
// COLOR0 as UBYTE4 (bytes 0x40, 0x80, 0xff, 0x00: 64, 128, 255, 0), TEXCOORD0 as SHORT2 (128, -64, with z 0 and w 1
// supplied) and TEXCOORD1 as SHORT4 (-255, 51, 102, 255), and writes each through constants as a colour; the same
// shader then reads COLOR0 as D3DCOLOR (normalized) for contrast. Inputs no element feeds read zeros, and a
// specular colour the vertex shader leaves unwritten reads opaque black.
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

struct vertex { float x, y, z; uint8_t color[4]; int16_t pair[2]; int16_t quad[4]; };

static int draw(IDirect3DDevice9 *device, const float *scale, const float *offset) {
    const uint8_t c[4] = {0x40, 0x80, 0xff, 0x00};
    const struct vertex q[4] = {
        {-1, -1, 0.5f, {c[0], c[1], c[2], c[3]}, {128, -64}, {-255, 51, 102, 255}},
        {1, -1, 0.5f, {c[0], c[1], c[2], c[3]}, {128, -64}, {-255, 51, 102, 255}},
        {-1, 1, 0.5f, {c[0], c[1], c[2], c[3]}, {128, -64}, {-255, 51, 102, 255}},
        {1, 1, 0.5f, {c[0], c[1], c[2], c[3]}, {128, -64}, {-255, 51, 102, 255}}};
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 0, scale, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 1, offset, 1) == D3D_OK);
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

// oD0 = c0 * v[register] + c1, for v1 (COLOR0), v2 (TEXCOORD0) or v3 (TEXCOORD1).
#define SHADER(r) { \
    0xfffe0101, \
    0x0000001f, 0x80000000, 0x900f0000,     /* dcl_position v0 */ \
    0x0000001f, 0x8000000a, 0x900f0001,     /* dcl_color v1 */ \
    0x0000001f, 0x80000005, 0x900f0002,     /* dcl_texcoord v2 */ \
    0x0000001f, 0x80010005, 0x900f0003,     /* dcl_texcoord1 v3 */ \
    0x00000001, 0xc00f0000, 0x90e40000,     /* mov oPos, v0 */ \
    0x00000004, 0xd00f0000, 0xa0e40000, 0x90e40000 | (r), 0xa0e40001,  /* mad oD0, c0, v[r], c1 */ \
    0x0000ffff }
static const DWORD color_vs[] = SHADER(1);
static const DWORD pair_vs[] = SHADER(2);
static const DWORD quad_vs[] = SHADER(3);
// ps_2_0: the specular colour (v1) plus (0.25, 0.5, 0.75, 0).
static const DWORD specular_ps[] = {
    0xffff0200,
    0x0200001f, 0x80000000, 0x900f0001,     /* dcl v1 */
    0x05000051, 0xa00f0000, 0x3e800000, 0x3f000000, 0x3f400000, 0x00000000,     /* def c0, 0.25, 0.5, 0.75, 0 */
    0x03000002, 0x800f0000, 0x90e40001, 0xa0e40000,     /* add r0, v1, c0 */
    0x02000001, 0x800f0800, 0x80e40000,     /* mov oC0, r0 */
    0x0000ffff};

int main(void) {
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DCAPS9 caps;
    EXPECT(d3d->lpVtbl->GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps) == D3D_OK && (caps.DeclTypes & D3DDTCAPS_UBYTE4));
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
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);

    const D3DVERTEXELEMENT9 integers[] = {{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 12, D3DDECLTYPE_UBYTE4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
        {0, 16, D3DDECLTYPE_SHORT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
        {0, 20, D3DDECLTYPE_SHORT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1}, D3DDECL_END()};
    const D3DVERTEXELEMENT9 normalized[] = {{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 12, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
        {0, 16, D3DDECLTYPE_SHORT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
        {0, 20, D3DDECLTYPE_SHORT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1}, D3DDECL_END()};
    IDirect3DVertexDeclaration9 *integer_declaration = NULL, *normal_declaration = NULL;
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, integers, &integer_declaration) == D3D_OK);
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, normalized, &normal_declaration) == D3D_OK);
    IDirect3DVertexShader9 *color = NULL, *pair = NULL, *quad = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, color_vs, &color) == D3D_OK);
    EXPECT(device->lpVtbl->CreateVertexShader(device, pair_vs, &pair) == D3D_OK);
    EXPECT(device->lpVtbl->CreateVertexShader(device, quad_vs, &quad) == D3D_OK);
    const float none[4] = {0, 0, 0, 0}, ones[4] = {1, 1, 1, 1}, bytes[4] = {1 / 255.0f, 1 / 255.0f, 1 / 255.0f, 1 / 255.0f};
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, integer_declaration) == D3D_OK);

    // UBYTE4: (64, 128, 255, 0) / 255 is 0x4080ff.
    EXPECT(device->lpVtbl->SetVertexShader(device, color) == D3D_OK);
    if (draw(device, bytes, none)) return 1;
    EXPECT(near(centre, 0x4080ff));
    // SHORT2: (128 / 255, -64 / -255, z 0 + 0.5): 0x804080.
    EXPECT(device->lpVtbl->SetVertexShader(device, pair) == D3D_OK);
    const float pair_scale[4] = {1 / 255.0f, -1 / 255.0f, 1, 1}, pair_offset[4] = {0, 0, 0.5f, 0};
    if (draw(device, pair_scale, pair_offset)) return 1;
    EXPECT(near(centre, 0x804080));
    // SHORT4: (-255 / -255, 51 / 255, 102 / 255): 0xff3366.
    EXPECT(device->lpVtbl->SetVertexShader(device, quad) == D3D_OK);
    const float quad_scale[4] = {-1 / 255.0f, 1 / 255.0f, 1 / 255.0f, 1};
    if (draw(device, quad_scale, none)) return 1;
    EXPECT(near(centre, 0xff3366));
    // The same bytes as D3DCOLOR read normalized, as B, G, R, A: (1, 0.5, 0.25).
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, normal_declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, color) == D3D_OK);
    if (draw(device, ones, none)) return 1;
    EXPECT(near(centre, 0xff8040));

    // Inputs no element feeds read zeros (the draw is not dropped): v1 to v3 from positions alone, plus
    // (0.25, 0.5, 0.75).
    const D3DVERTEXELEMENT9 positions[] = {{0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, D3DDECL_END()};
    IDirect3DVertexDeclaration9 *position_declaration = NULL;
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, positions, &position_declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, position_declaration) == D3D_OK);
    const float quarters[4] = {0.25f, 0.5f, 0.75f, 1};
    if (draw(device, ones, quarters)) return 1;
    EXPECT(near(centre, 0x4080bf));
    // A specular colour the vertex shader leaves unwritten reads opaque black (the diffuse one white).
    IDirect3DPixelShader9 *specular = NULL;
    EXPECT(device->lpVtbl->CreatePixelShader(device, specular_ps, &specular) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, specular) == D3D_OK);
    if (draw(device, ones, none)) return 1;
    EXPECT(near(centre, 0x4080bf));
    EXPECT(device->lpVtbl->SetPixelShader(device, NULL) == D3D_OK);
    specular->lpVtbl->Release(specular);
    position_declaration->lpVtbl->Release(position_declaration);

    color->lpVtbl->Release(color);
    pair->lpVtbl->Release(pair);
    quad->lpVtbl->Release(quad);
    integer_declaration->lpVtbl->Release(integer_declaration);
    normal_declaration->lpVtbl->Release(normal_declaration);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 integer vertex inputs: ok\n");
    return 0;
}
