// Tezhip's Direct3D 9 ProcessVertices: fixed function's vertices (a projection
// leaving w 2, a viewport offset with a depth range) into an XYZRHW | DIFFUSE buffer, as screen positions with 1/w and
// their colours; D3DPV_DONOTCOPYDATA writing positions alone; a vs_1_1 shader's from a first vertex past 0 into a
// destination declaration's POSITIONT, COLOR0 and TEXCOORD0 past its first vertex; the processed buffer drawn; and
// the refusals (no destination, a destination without FVF or declaration, a range past its end).
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 16

static int close_to(float got, float want) {
    if (fabsf(got - want) <= 1e-4f) return 1;
    fprintf(stderr, "got %.6f, expected %.6f\n", got, want);
    return 0;
}

struct source { float x, y, z; DWORD color; };
struct screen { float x, y, z, rhw; DWORD color; };
struct shaded { float x, y, z, rhw; DWORD color; float s, t; };

static const struct source quad[4] = {
    {-1, 1, 0.25f, 0xff102030}, {1, 1, 0.5f, 0x80405060}, {-1, -1, 0.75f, 0x00708090}, {0.5f, -0.5f, 1, 0xffa0b0c0},
};

// vs_1_1: dcl_position v0; mov oPos, v0; mov oD0, c0; add oT0.xy, v0, c1.
static const DWORD shader_vs[] = {0xfffe0101, 0x0000001f, 0x80000000, 0x900f0000, 0x00000001, 0xc00f0000, 0x90e40000,
    0x00000001, 0xd00f0000, 0xa0e40000, 0x00000002, 0xe0030000, 0x90e40000, 0xa0e40001, 0x0000ffff};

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
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);

    IDirect3DVertexBuffer9 *source = NULL;
    void *data = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof quad, 0, D3DFVF_XYZ | D3DFVF_DIFFUSE, D3DPOOL_DEFAULT, &source, NULL) == D3D_OK);
    EXPECT(source->lpVtbl->Lock(source, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, quad, sizeof quad);
    EXPECT(source->lpVtbl->Unlock(source) == D3D_OK);
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, source, 0, sizeof quad[0]) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE) == D3D_OK);

    // Fixed function: the projection leaves w 2; the viewport is (2, 4) 8 x 8 with depths 0.25 to 0.75.
    D3DMATRIX projection;
    memset(&projection, 0, sizeof projection);
    projection._11 = 1; projection._22 = 1; projection._33 = 1; projection._44 = 2;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_PROJECTION, &projection) == D3D_OK);
    D3DVIEWPORT9 viewport = {2, 4, 8, 8, 0.25f, 0.75f};
    EXPECT(device->lpVtbl->SetViewport(device, &viewport) == D3D_OK);
    IDirect3DVertexBuffer9 *screen = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, 4 * sizeof(struct screen), 0, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_SYSTEMMEM, &screen, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->ProcessVertices(device, 0, 0, 4, screen, NULL, 0) == D3D_OK);
    struct screen *out = NULL;
    EXPECT(screen->lpVtbl->Lock(screen, 0, 0, (void **)&out, D3DLOCK_READONLY) == D3D_OK);
    for (int i = 0; i < 4; i++) {
        EXPECT(close_to(out[i].x, (quad[i].x / 2 + 1) * 0.5f * 8 + 2));
        EXPECT(close_to(out[i].y, (1 - quad[i].y / 2) * 0.5f * 8 + 4));
        EXPECT(close_to(out[i].z, quad[i].z / 2 * 0.5f + 0.25f));
        EXPECT(close_to(out[i].rhw, 0.5f));
        if (out[i].color != quad[i].color) { fprintf(stderr, "vertex %d colour %08x, expected %08x\n", i, (unsigned)out[i].color, (unsigned)quad[i].color); return 1; }
    }
    EXPECT(screen->lpVtbl->Unlock(screen) == D3D_OK);

    // D3DPV_DONOTCOPYDATA: positions alone.
    EXPECT(screen->lpVtbl->Lock(screen, 0, 0, (void **)&out, 0) == D3D_OK);
    for (int i = 0; i < 4; i++) { out[i].x = -1; out[i].color = 0x12345678; }
    EXPECT(screen->lpVtbl->Unlock(screen) == D3D_OK);
    EXPECT(device->lpVtbl->ProcessVertices(device, 0, 0, 4, screen, NULL, D3DPV_DONOTCOPYDATA) == D3D_OK);
    EXPECT(screen->lpVtbl->Lock(screen, 0, 0, (void **)&out, D3DLOCK_READONLY) == D3D_OK);
    for (int i = 0; i < 4; i++) {
        EXPECT(close_to(out[i].x, (quad[i].x / 2 + 1) * 0.5f * 8 + 2));
        EXPECT(out[i].color == 0x12345678);
    }
    EXPECT(screen->lpVtbl->Unlock(screen) == D3D_OK);

    // A vs_1_1 shader, from vertex 1 into a declaration's vertices from 1.
    D3DMATRIX identity;
    memset(&identity, 0, sizeof identity);
    identity._11 = 1; identity._22 = 1; identity._33 = 1; identity._44 = 1;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_PROJECTION, &identity) == D3D_OK);
    D3DVIEWPORT9 whole = {0, 0, SIZE, SIZE, 0, 1};
    EXPECT(device->lpVtbl->SetViewport(device, &whole) == D3D_OK);
    IDirect3DVertexShader9 *vs = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, shader_vs, &vs) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, vs) == D3D_OK);
    const float constants[8] = {1, 0.5f, 0.25f, 1, 10, 20, 0, 0};
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 0, constants, 2) == D3D_OK);
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITIONT, 0},
        {0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
        {0, 20, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
        D3DDECL_END(),
    };
    IDirect3DVertexDeclaration9 *declaration = NULL;
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, elements, &declaration) == D3D_OK);
    IDirect3DVertexBuffer9 *shaded = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, 4 * sizeof(struct shaded), 0, 0, D3DPOOL_SYSTEMMEM, &shaded, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->ProcessVertices(device, 1, 1, 3, shaded, declaration, 0) == D3D_OK);
    struct shaded *processed = NULL;
    EXPECT(shaded->lpVtbl->Lock(shaded, 0, 0, (void **)&processed, D3DLOCK_READONLY) == D3D_OK);
    EXPECT(processed[0].x == 0 && processed[0].color == 0);
    for (int i = 1; i < 4; i++) {
        EXPECT(close_to(processed[i].x, (quad[i].x + 1) * 0.5f * SIZE));
        EXPECT(close_to(processed[i].y, (1 - quad[i].y) * 0.5f * SIZE));
        EXPECT(close_to(processed[i].z, quad[i].z));
        EXPECT(close_to(processed[i].rhw, 1));
        if (processed[i].color != 0xffff8040) { fprintf(stderr, "vertex %d colour %08x\n", i, (unsigned)processed[i].color); return 1; }
        EXPECT(close_to(processed[i].s, quad[i].x + 10) && close_to(processed[i].t, quad[i].y + 20));
    }
    EXPECT(shaded->lpVtbl->Unlock(shaded) == D3D_OK);

    // Refused: no destination, a destination without FVF or declaration, past the destination's end.
    EXPECT(device->lpVtbl->ProcessVertices(device, 0, 0, 4, NULL, declaration, 0) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->ProcessVertices(device, 0, 0, 4, shaded, NULL, 0) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->ProcessVertices(device, 0, 2, 3, shaded, declaration, 0) == D3DERR_INVALIDCALL);

    // The processed buffer draws: a full quad of fixed function's green, then drawn pre-transformed.
    EXPECT(device->lpVtbl->SetVertexShader(device, NULL) == D3D_OK);
    struct source full[4] = {{-1, 1, 0.5f, 0xff00ff00}, {1, 1, 0.5f, 0xff00ff00}, {-1, -1, 0.5f, 0xff00ff00}, {1, -1, 0.5f, 0xff00ff00}};
    EXPECT(source->lpVtbl->Lock(source, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, full, sizeof full);
    EXPECT(source->lpVtbl->Unlock(source) == D3D_OK);
    EXPECT(device->lpVtbl->ProcessVertices(device, 0, 0, 4, screen, NULL, 0) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xffff0000, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, screen, 0, sizeof(struct screen)) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    const uint32_t centre = ((const uint32_t *)((const uint8_t *)locked.pBits + (SIZE / 2) * locked.Pitch))[SIZE / 2] & 0xffffff;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    if (centre != 0x00ff00) { fprintf(stderr, "centre %06x, expected 00ff00\n", centre); return 1; }

    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, NULL, 0, 0) == D3D_OK);
    shaded->lpVtbl->Release(shaded);
    declaration->lpVtbl->Release(declaration);
    vs->lpVtbl->Release(vs);
    screen->lpVtbl->Release(screen);
    source->lpVtbl->Release(source);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 ProcessVertices: ok\n");
    return 0;
}
