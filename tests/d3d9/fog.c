// Tezhip's Direct3D 9 fog: table fog's three equations per pixel of the pixel's z; vertex fog
// through fixed function (the specular alpha of pre-transformed vertices, the linear equation of the eye depth, start
// equal to end fogging fully) and through a shader's oFog; table fog under a perspective projection reading the eye
// depth rather than z; table fog ignoring a shader's oFog; Shader Model 3 pixel shaders and FOGENABLE off unfogged.
// The quads are red, the fog green: a factor f leaves (255 f, 255 (1 - f), 0).
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 4

static DWORD as_dword(float f) { DWORD d; memcpy(&d, &f, 4); return d; }

// Pixel (1, 1) of the back buffer as 0x00RRGGBB.
static int pixel_of(IDirect3DDevice9 *device, uint32_t *pixel) {
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    *pixel = ((const uint32_t *)((const uint8_t *)locked.pBits + locked.Pitch))[1] & 0x00ffffffu;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    return 0;
}

// Whether `pixel` is the fog factor `f`'s colour, within 2 a channel.
static int fogged(uint32_t pixel, float f) {
    int r = (int)((pixel >> 16) & 0xff), g = (int)((pixel >> 8) & 0xff), b = (int)(pixel & 0xff);
    int er = (int)lrintf(255 * f), eg = (int)lrintf(255 * (1 - f));
    if (abs(r - er) > 2 || abs(g - eg) > 2 || b > 2) {
        fprintf(stderr, "pixel %06x, expected about %02x%02x00 (f %.3f)\n", pixel, er, eg, f);
        return 0;
    }
    return 1;
}

struct tl_vertex { float x, y, z, rhw; DWORD diffuse, specular; };
struct vertex { float x, y, z; DWORD diffuse; };

static int begin(IDirect3DDevice9 *device) {
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    return 0;
}

// A pre-transformed quad over the target at depth `z`, its specular alpha `fog`.
static int draw_tl(IDirect3DDevice9 *device, float z, DWORD fog, uint32_t *pixel) {
    const float l = -0.5f, r = SIZE - 0.5f;
    const DWORD s = fog << 24;
    const struct tl_vertex q[4] = {{l, l, z, 1, 0xffff0000, s}, {r, l, z, 1, 0xffff0000, s}, {l, r, z, 1, 0xffff0000, s}, {r, r, z, 1, 0xffff0000, s}};
    EXPECT(device->lpVtbl->SetVertexShader(device, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR) == D3D_OK);
    if (begin(device)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return pixel_of(device, pixel);
}

// An untransformed quad from (-e, -e) to (e, e) at `z`, through the vertex shader bound (or fixed function).
static int draw_xyz(IDirect3DDevice9 *device, float e, float z, uint32_t *pixel) {
    const struct vertex q[4] = {{-e, -e, z, 0xffff0000}, {e, -e, z, 0xffff0000}, {-e, e, z, 0xffff0000}, {e, e, z, 0xffff0000}};
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE) == D3D_OK);
    if (begin(device)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return pixel_of(device, pixel);
}

static int set(IDirect3DDevice9 *device, DWORD table, DWORD vertex, float start, float end, float density) {
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FOGTABLEMODE, table) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FOGVERTEXMODE, vertex) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FOGSTART, as_dword(start)) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FOGEND, as_dword(end)) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FOGDENSITY, as_dword(density)) == D3D_OK);
    return 0;
}

// vs_1_1: the position and colour through, oFog 0.25.
static const DWORD foggy_vs[] = {
    0xfffe0101,
    0x0000001f, 0x80000000, 0x900f0000,             // dcl_position v0
    0x0000001f, 0x8000000a, 0x900f0001,             // dcl_color v1
    0x00000051, 0xa00f0000, 0x3e800000, 0, 0, 0,    // def c0, 0.25, 0, 0, 0
    0x00000001, 0xc00f0000, 0x90e40000,             // mov oPos, v0
    0x00000001, 0xd00f0000, 0x90e40001,             // mov oD0, v1
    0x00000001, 0xc0010001, 0xa0000000,             // mov oFog.x, c0.x
    0x0000ffff,
};
// vs_1_1: positions scaled to w 2 (clip z 1, so depth 0.5), the colour through.
static const DWORD deep_vs[] = {
    0xfffe0101,
    0x0000001f, 0x80000000, 0x900f0000,                             // dcl_position v0
    0x0000001f, 0x8000000a, 0x900f0001,                             // dcl_color v1
    0x00000051, 0xa00f0001, 0x40000000, 0x40000000, 0x3f800000, 0x40000000,   // def c1, 2, 2, 1, 2
    0x00000005, 0xc00f0000, 0x90e40000, 0xa0e40001,                 // mul oPos, v0, c1
    0x00000001, 0xd00f0000, 0x90e40001,                             // mov oD0, v1
    0x0000ffff,
};
// vs_1_1: no oFog, oD1 0.25 (its alpha vertex fog's factor).
static const DWORD specular_vs[] = {
    0xfffe0101,
    0x0000001f, 0x80000000, 0x900f0000,                             // dcl_position v0
    0x0000001f, 0x8000000a, 0x900f0001,                             // dcl_color v1
    0x00000051, 0xa00f0000, 0x3e800000, 0x3e800000, 0x3e800000, 0x3e800000,   // def c0, 0.25, 0.25, 0.25, 0.25
    0x00000001, 0xc00f0000, 0x90e40000,                             // mov oPos, v0
    0x00000001, 0xd00f0000, 0x90e40001,                             // mov oD0, v1
    0x00000001, 0xd00f0001, 0xa0e40000,                             // mov oD1, c0
    0x0000ffff,
};
static const DWORD ps_1_1[] = { 0xffff0101, 0x00000001, 0x800f0000, 0x90e40000, 0x0000ffff };   // mov r0, v0
static const DWORD ps_2_0[] = {
    0xffff0200,
    0x0200001f, 0x80000000, 0x900f0000,             // dcl v0
    0x02000001, 0x800f0800, 0x90e40000,             // mov oC0, v0
    0x0000ffff,
};
static const DWORD ps_3_0[] = {
    0xffff0300,
    0x0200001f, 0x8000000a, 0x900f0000,             // dcl_color v0
    0x02000001, 0x800f0800, 0x90e40000,             // mov oC0, v0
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
    EXPECT(device->lpVtbl->GetDeviceCaps(device, &caps) == D3D_OK);
    EXPECT(caps.RasterCaps & D3DPRASTERCAPS_FOGTABLE && caps.RasterCaps & D3DPRASTERCAPS_FOGVERTEX && caps.RasterCaps & D3DPRASTERCAPS_WFOG);

    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FOGCOLOR, 0xff00ff00) == D3D_OK);
    uint32_t pixel = 0;

    // FOGENABLE off: no fog, whatever the modes.
    if (set(device, D3DFOG_LINEAR, D3DFOG_NONE, 0, 1, 1)) return 1;
    if (draw_tl(device, 0.25f, 0x00, &pixel)) return 1;
    EXPECT(fogged(pixel, 1));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FOGENABLE, TRUE) == D3D_OK);

    // Vertex fog of pre-transformed vertices: the specular alpha (0x80).
    if (set(device, D3DFOG_NONE, D3DFOG_LINEAR, 0, 1, 1)) return 1;
    if (draw_tl(device, 0.25f, 0x80, &pixel)) return 1;
    EXPECT(fogged(pixel, 128.0f / 255));
    // Table fog per pixel of z = 0.5: linear (start 0, end 1), exp and exp2 (density 1).
    if (set(device, D3DFOG_LINEAR, D3DFOG_NONE, 0, 1, 1)) return 1;
    if (draw_tl(device, 0.25f, 0x00, &pixel)) return 1;
    EXPECT(fogged(pixel, 0.75f));
    if (set(device, D3DFOG_EXP, D3DFOG_NONE, 0, 1, 1)) return 1;
    if (draw_tl(device, 0.5f, 0x00, &pixel)) return 1;
    EXPECT(fogged(pixel, expf(-0.5f)));
    // Table fog reads the biased depth: z 0.25 with DEPTHBIAS 0.25 fogs as 0.5 (linear, 0 to 1).
    if (set(device, D3DFOG_LINEAR, D3DFOG_NONE, 0, 1, 1)) return 1;
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DEPTHBIAS, as_dword(0.25f)) == D3D_OK);
    if (draw_tl(device, 0.25f, 0x00, &pixel)) return 1;
    EXPECT(fogged(pixel, 0.5f));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DEPTHBIAS, 0) == D3D_OK);
    // Linear table fog with start = end (0.5) steps there: z 0.4 is clear, z 0.6 fogged.
    if (set(device, D3DFOG_LINEAR, D3DFOG_NONE, 0.5f, 0.5f, 1)) return 1;
    if (draw_tl(device, 0.4f, 0x00, &pixel)) return 1;
    EXPECT(fogged(pixel, 1));
    if (draw_tl(device, 0.6f, 0x00, &pixel)) return 1;
    EXPECT(fogged(pixel, 0));
    if (set(device, D3DFOG_EXP2, D3DFOG_NONE, 0, 1, 1)) return 1;
    if (draw_tl(device, 0.5f, 0x00, &pixel)) return 1;
    EXPECT(fogged(pixel, expf(-0.25f)));

    // Fixed-function vertex fog: linear of the eye depth 0.5; start equal to end fogs fully.
    if (set(device, D3DFOG_NONE, D3DFOG_LINEAR, 0, 1, 1)) return 1;
    if (draw_xyz(device, 1, 0.5f, &pixel)) return 1;
    EXPECT(fogged(pixel, 0.5f));
    if (set(device, D3DFOG_NONE, D3DFOG_EXP, 0, 1, 2)) return 1;
    if (draw_xyz(device, 1, 0.5f, &pixel)) return 1;
    EXPECT(fogged(pixel, expf(-1)));
    if (set(device, D3DFOG_NONE, D3DFOG_LINEAR, 0.5f, 0.5f, 1)) return 1;
    if (draw_xyz(device, 1, 0.1f, &pixel)) return 1;
    EXPECT(fogged(pixel, 0));

    // Table fog under a perspective projection (near 1, far 4) reads the eye depth: the quad 2 from the eye is half
    // fogged from 0 to 4, where its z (2/3) would leave 0.83.
    D3DMATRIX projection;
    memset(&projection, 0, sizeof projection);
    projection._11 = projection._22 = 1;
    projection._33 = 4.0f / 3;
    projection._34 = 1;
    projection._43 = -4.0f / 3;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_PROJECTION, &projection) == D3D_OK);
    if (set(device, D3DFOG_LINEAR, D3DFOG_NONE, 0, 4, 1)) return 1;
    if (draw_xyz(device, 2, 2, &pixel)) return 1;
    EXPECT(fogged(pixel, 0.5f));
    D3DMATRIX identity;
    memset(&identity, 0, sizeof identity);
    identity._11 = identity._22 = identity._33 = identity._44 = 1;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_PROJECTION, &identity) == D3D_OK);

    // A vertex shader's oFog (0.25) is vertex fog's factor, through ps_1_1 and ps_2_0; table fog ignores it.
    IDirect3DVertexShader9 *vs = NULL;
    IDirect3DPixelShader9 *ps1 = NULL, *ps2 = NULL, *ps3 = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, foggy_vs, &vs) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_1_1, &ps1) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_2_0, &ps2) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_3_0, &ps3) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, vs) == D3D_OK);
    if (set(device, D3DFOG_NONE, D3DFOG_LINEAR, 0, 1, 1)) return 1;
    EXPECT(device->lpVtbl->SetPixelShader(device, ps1) == D3D_OK);
    if (draw_xyz(device, 1, 0.5f, &pixel)) return 1;
    EXPECT(fogged(pixel, 0.25f));
    EXPECT(device->lpVtbl->SetPixelShader(device, ps2) == D3D_OK);
    if (draw_xyz(device, 1, 0.5f, &pixel)) return 1;
    EXPECT(fogged(pixel, 0.25f));
    if (set(device, D3DFOG_LINEAR, D3DFOG_NONE, 0, 1, 1)) return 1;
    if (draw_xyz(device, 1, 0.4f, &pixel)) return 1;
    EXPECT(fogged(pixel, 0.6f));
    // Table fog with a vertex shader: of the pixel's w (2) under a projection that is not orthographic, of its z
    // (0.5) under an orthographic one; linear from 0 to 4.
    IDirect3DVertexShader9 *deep = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, deep_vs, &deep) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, deep) == D3D_OK);
    if (set(device, D3DFOG_LINEAR, D3DFOG_NONE, 0, 4, 1)) return 1;
    D3DMATRIX skewed = identity;
    skewed._44 = 1.01f;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_PROJECTION, &skewed) == D3D_OK);
    if (draw_xyz(device, 1, 1, &pixel)) return 1;
    EXPECT(fogged(pixel, 0.5f));
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_PROJECTION, &identity) == D3D_OK);
    if (draw_xyz(device, 1, 1, &pixel)) return 1;
    EXPECT(fogged(pixel, 0.875f));
    deep->lpVtbl->Release(deep);
    // Without oFog, a shader's vertex fog factor is its oD1 alpha (0.25).
    IDirect3DVertexShader9 *specular = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, specular_vs, &specular) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, specular) == D3D_OK);
    if (set(device, D3DFOG_NONE, D3DFOG_LINEAR, 0, 1, 1)) return 1;
    if (draw_xyz(device, 1, 0.5f, &pixel)) return 1;
    EXPECT(fogged(pixel, 0.25f));
    specular->lpVtbl->Release(specular);
    // Pre-transformed vertices fog by w (1 / rhw) under a projection that is not orthographic: rhw 0.5, linear 0 to
    // 4, fogs half (z 0.25 would leave 0.94).
    EXPECT(device->lpVtbl->SetVertexShader(device, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_PROJECTION, &skewed) == D3D_OK);
    if (set(device, D3DFOG_LINEAR, D3DFOG_NONE, 0, 4, 1)) return 1;
    {
        const float l = -0.5f, r = SIZE - 0.5f;
        const struct tl_vertex q[4] = {{l, l, 0.25f, 0.5f, 0xffff0000, 0}, {r, l, 0.25f, 0.5f, 0xffff0000, 0}, {l, r, 0.25f, 0.5f, 0xffff0000, 0},
            {r, r, 0.25f, 0.5f, 0xffff0000, 0}};
        EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR) == D3D_OK);
        if (begin(device)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        if (pixel_of(device, &pixel)) return 1;
        EXPECT(fogged(pixel, 0.5f));
    }
    // Fixed function takes an XYZW position's w as 1: z 0.5 at w 0.5 fogs as depth 0.5 (linear, 0 to 1).
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_PROJECTION, &identity) == D3D_OK);
    if (set(device, D3DFOG_LINEAR, D3DFOG_NONE, 0, 1, 1)) return 1;
    {
        struct { float x, y, z, w; DWORD diffuse; } q[4] = {{-1, -1, 0.5f, 0.5f, 0xffff0000}, {1, -1, 0.5f, 0.5f, 0xffff0000},
            {-1, 1, 0.5f, 0.5f, 0xffff0000}, {1, 1, 0.5f, 0.5f, 0xffff0000}};
        EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZW | D3DFVF_DIFFUSE) == D3D_OK);
        if (begin(device)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        if (pixel_of(device, &pixel)) return 1;
        EXPECT(fogged(pixel, 0.5f));
    }
    EXPECT(device->lpVtbl->SetPixelShader(device, ps2) == D3D_OK);
    // Shader Model 3 pixel shaders fog themselves: none applied.
    EXPECT(device->lpVtbl->SetVertexShader(device, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps3) == D3D_OK);
    if (draw_xyz(device, 1, 0.5f, &pixel)) return 1;
    EXPECT(fogged(pixel, 1));
    // Within one pass, FOGCOLOR set while the ps_3_0 shader draws (it reads no fog words) reaches ps_2_0's next draw: a
    // pixel program's change pushes the words it reads again. Table fog keeps 0.6 of the red quad, over blue fog.
    {
        if (set(device, D3DFOG_LINEAR, D3DFOG_NONE, 0, 1, 1)) return 1;
        const struct vertex q[4] = {{-1, -1, 0.4f, 0xffff0000}, {1, -1, 0.4f, 0xffff0000}, {-1, 1, 0.4f, 0xffff0000}, {1, 1, 0.4f, 0xffff0000}};
        EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE) == D3D_OK);
        EXPECT(device->lpVtbl->SetPixelShader(device, ps2) == D3D_OK);
        if (begin(device)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        EXPECT(device->lpVtbl->SetPixelShader(device, ps3) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FOGCOLOR, 0xff0000ff) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        EXPECT(device->lpVtbl->SetPixelShader(device, ps2) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        if (pixel_of(device, &pixel)) return 1;
        const int r = (int)((pixel >> 16) & 0xff), g = (int)((pixel >> 8) & 0xff), b = (int)(pixel & 0xff);
        if (abs(r - 153) > 2 || g > 2 || abs(b - 102) > 2) fprintf(stderr, "pixel %06x, expected about 990066\n", pixel);
        EXPECT(abs(r - 153) <= 2 && g <= 2 && abs(b - 102) <= 2);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_FOGCOLOR, 0xff00ff00) == D3D_OK);
    }
    EXPECT(device->lpVtbl->SetPixelShader(device, NULL) == D3D_OK);

    vs->lpVtbl->Release(vs);
    ps1->lpVtbl->Release(ps1);
    ps2->lpVtbl->Release(ps2);
    ps3->lpVtbl->Release(ps3);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 fog: ok\n");
    return 0;
}
