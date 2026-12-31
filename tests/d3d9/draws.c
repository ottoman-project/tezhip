// Tezhip's Direct3D 9 draws with shaders: vertex and pixel shaders made from Shader Model 2
// bytecode (tests/d3d9/draws.hlsl), their constants, and DrawPrimitive and DrawIndexedPrimitive into the back
// buffer, read back through GetRenderTargetData. Each draw checks one thing the draw path records: constants
// changing between draws, Direct3D 9's pixel centres (the half-pixel offset), blending, the depth test,
// culling, the viewport and the scissor test; and the calls' refusals (outside a scene, no index buffer, the
// wrong stage's bytecode, constants out of range).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 8

static ULONG refs(IUnknown *object) { object->lpVtbl->AddRef(object); return object->lpVtbl->Release(object); }

static DWORD *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof path, "%s/draws.%s.d3dbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    DWORD *bytes = malloc(*size);
    if (fread(bytes, 1, *size, f) != *size) { free(bytes); bytes = NULL; }
    fclose(f);
    return bytes;
}

struct vertex { float x, y, z, w; DWORD color; };

// The back buffer as 0x00RRGGBB.
static int read_back(IDirect3DDevice9 *device, uint32_t *pixels) {
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    for (UINT y = 0; y < SIZE; y++)
        for (UINT x = 0; x < SIZE; x++)
            pixels[y * SIZE + x] = ((const uint32_t *)((const uint8_t *)locked.pBits + y * locked.Pitch))[x] & 0x00ffffffu;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    return 0;
}

// Every pixel of the rectangle [x0, x1) by [y0, y1) is `inside`, every other `outside`.
static int expect_rect(const uint32_t *pixels, int x0, int y0, int x1, int y1, uint32_t inside, uint32_t outside, int line) {
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++) {
            uint32_t want = x >= x0 && x < x1 && y >= y0 && y < y1 ? inside : outside;
            if (pixels[y * SIZE + x] != want) {
                fprintf(stderr, "line %d: pixel (%d, %d) is %06x, expected %06x\n", line, x, y, pixels[y * SIZE + x], want);
                return 1;
            }
        }
    return 0;
}
#define EXPECT_RECT(pixels, x0, y0, x1, y1, inside, outside) EXPECT(expect_rect(pixels, x0, y0, x1, y1, inside, outside, __LINE__) == 0)

// Within 1 of `want` in each channel.
static int near(uint32_t got, uint32_t want) {
    for (int shift = 0; shift < 24; shift += 8) {
        int a = (int)((got >> shift) & 0xff), b = (int)((want >> shift) & 0xff);
        if (a - b > 1 || b - a > 1) return 0;
    }
    return 1;
}

static int clear(IDirect3DDevice9 *device, D3DCOLOR color) {
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, color, 1.0f, 0) == D3D_OK);
    return 0;
}

static int set_transform(IDirect3DDevice9 *device, float sx, float sy, float ox, float oy, float z) {
    const float scale[4] = {sx, sy, 1, 1}, offset[4] = {ox, oy, z, 0};
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 0, scale, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 1, offset, 1) == D3D_OK);
    return 0;
}

static int set_tint(IDirect3DDevice9 *device, float r, float g, float b, float a) {
    const float tint[4] = {r, g, b, a};
    EXPECT(device->lpVtbl->SetPixelShaderConstantF(device, 0, tint, 1) == D3D_OK);
    return 0;
}

static int run(IDirect3D9 *d3d, HWND window, const char *directory, DWORD flags) {
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = SIZE;
    parameters.BackBufferHeight = SIZE;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    parameters.EnableAutoDepthStencil = TRUE;
    parameters.AutoDepthStencilFormat = D3DFMT_D24S8;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, flags, &parameters, &device) == D3D_OK);

    // Shaders: made from their stage's bytecode alone, their function given back, bound without references.
    size_t vs_size = 0, ps_size = 0;
    DWORD *vs_code = load(directory, "vs_main", &vs_size), *ps_code = load(directory, "ps_main", &ps_size);
    EXPECT(vs_code != NULL && ps_code != NULL);
    IDirect3DVertexShader9 *vs = NULL;
    IDirect3DPixelShader9 *ps = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, ps_code, &vs) == D3DERR_INVALIDCALL && vs == NULL);
    EXPECT(device->lpVtbl->CreatePixelShader(device, vs_code, &ps) == D3DERR_INVALIDCALL && ps == NULL);
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs_code, &vs) == D3D_OK && vs != NULL);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_code, &ps) == D3D_OK && ps != NULL);
    UINT size = 0;
    EXPECT(vs->lpVtbl->GetFunction(vs, NULL, &size) == D3D_OK && size == vs_size);
    DWORD function[256];
    EXPECT(size <= sizeof function && vs->lpVtbl->GetFunction(vs, function, &size) == D3D_OK && memcmp(function, vs_code, vs_size) == 0);
    EXPECT(device->lpVtbl->SetVertexShader(device, vs) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps) == D3D_OK);
    EXPECT(refs((IUnknown *)vs) == 1 && refs((IUnknown *)ps) == 1);
    IDirect3DVertexShader9 *got_vs = NULL;
    EXPECT(device->lpVtbl->GetVertexShader(device, &got_vs) == D3D_OK && got_vs == vs && refs((IUnknown *)vs) == 2);
    got_vs->lpVtbl->Release(got_vs);

    // Constants: set and read back; past each stage's registers refused.
    float row[4] = {1, 2, 3, 4}, back[4] = {0};
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 255, row, 1) == D3D_OK);
    EXPECT(device->lpVtbl->GetVertexShaderConstantF(device, 255, back, 1) == D3D_OK && memcmp(row, back, sizeof row) == 0);
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 255, row, 2) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetPixelShaderConstantF(device, 224, row, 1) == D3DERR_INVALIDCALL);
    int integers[4] = {1, 2, 3, 4}, integers_back[4] = {0};
    BOOL booleans[2] = {TRUE, 7}, booleans_back[2] = {0};
    EXPECT(device->lpVtbl->SetPixelShaderConstantI(device, 15, integers, 1) == D3D_OK);
    EXPECT(device->lpVtbl->GetPixelShaderConstantI(device, 15, integers_back, 1) == D3D_OK && memcmp(integers, integers_back, sizeof integers) == 0);
    EXPECT(device->lpVtbl->SetVertexShaderConstantB(device, 14, booleans, 2) == D3D_OK);
    EXPECT(device->lpVtbl->GetVertexShaderConstantB(device, 14, booleans_back, 2) == D3D_OK && booleans_back[0] == 1 && booleans_back[1] == 1);
    EXPECT(device->lpVtbl->SetVertexShaderConstantB(device, 15, booleans, 2) == D3DERR_INVALIDCALL);

    // A quad (a strip) of vertices at (±1, ±1) and an index buffer of its two triangles, wound clockwise.
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
        D3DDECL_END()};
    IDirect3DVertexDeclaration9 *declaration = NULL;
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, elements, &declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, declaration) == D3D_OK);
    const struct vertex quad[8] = {
        {-1, 1, 0.5f, 1, 0xffffffff}, {1, 1, 0.5f, 1, 0xffffffff}, {-1, -1, 0.5f, 1, 0xffffffff}, {1, -1, 0.5f, 1, 0xffffffff},
        // The same quad half transparent red, for blending.
        {-1, 1, 0.5f, 1, 0x80ff0000}, {1, 1, 0.5f, 1, 0x80ff0000}, {-1, -1, 0.5f, 1, 0x80ff0000}, {1, -1, 0.5f, 1, 0x80ff0000}};
    IDirect3DVertexBuffer9 *vb = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof quad, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &vb, NULL) == D3D_OK);
    void *data = NULL;
    EXPECT(vb->lpVtbl->Lock(vb, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, quad, sizeof quad);
    EXPECT(vb->lpVtbl->Unlock(vb) == D3D_OK);
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, vb, 0, sizeof(struct vertex)) == D3D_OK);
    const WORD triangles[6] = {0, 1, 2, 2, 1, 3};
    IDirect3DIndexBuffer9 *ib = NULL;
    EXPECT(device->lpVtbl->CreateIndexBuffer(device, sizeof triangles, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib, NULL) == D3D_OK);
    EXPECT(ib->lpVtbl->Lock(ib, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, triangles, sizeof triangles);
    EXPECT(ib->lpVtbl->Unlock(ib) == D3D_OK);
    uint32_t pixels[SIZE * SIZE];

    // Drawing is refused outside a scene and without a vertex declaration (the UP draws unbinding stream 0's buffer
    // all the same, not its stride); an indexed draw without an index buffer is taken and draws nothing.
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3DERR_INVALIDCALL);
    {
        IDirect3DVertexBuffer9 *got = NULL;
        UINT got_offset = 1, got_stride = 0;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->GetStreamSource(device, 0, &got, &got_offset, &got_stride) == D3D_OK);
        EXPECT(got == NULL && got_offset == 0 && got_stride == sizeof quad[0]);
        // Unbinding through SetStreamSource keeps the offset and stride too.
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, vb, 4, sizeof quad[0]) == D3D_OK);
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, NULL, 0, 0) == D3D_OK);
        EXPECT(device->lpVtbl->GetStreamSource(device, 0, &got, &got_offset, &got_stride) == D3D_OK);
        EXPECT(got == NULL && got_offset == 4 && got_stride == sizeof quad[0]);
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, vb, 0, sizeof quad[0]) == D3D_OK);
    }
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, declaration) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, (D3DPRIMITIVETYPE)7, 0, 2) == D3DERR_INVALIDCALL);

    // Constants changing between draws: the left half green, the right half blue, within one pass.
    if (clear(device, 0x000000)) return 1;
    if (set_transform(device, 0.5f, 1, -0.5f, 0, 0) || set_tint(device, 0, 1, 0, 1)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (set_transform(device, 0.5f, 1, 0.5f, 0, 0) || set_tint(device, 0, 0, 1, 1)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, 4, SIZE, 0x00ff00, 0x0000ff);

    // A MANAGED buffer's lock pointer stays and its contents too, even with DISCARD while the GPU may read it; a whole
    // DEFAULT buffer locked without DISCARD keeps its contents.
    {
        IDirect3DVertexBuffer9 *managed_vb = NULL;
        void *first = NULL, *second = NULL;
        EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof quad, 0, 0, D3DPOOL_MANAGED, &managed_vb, NULL) == D3D_OK);
        EXPECT(managed_vb->lpVtbl->Lock(managed_vb, 0, 0, &first, D3DLOCK_DISCARD) == D3D_OK);
        memcpy(first, quad, sizeof quad);
        EXPECT(managed_vb->lpVtbl->Unlock(managed_vb) == D3D_OK);
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, managed_vb, 0, sizeof(struct vertex)) == D3D_OK);
        if (clear(device, 0x000000) || set_transform(device, 1, 1, 0, 0, 0) || set_tint(device, 0, 1, 0, 1)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
        EXPECT(managed_vb->lpVtbl->Lock(managed_vb, 0, 0, &second, D3DLOCK_DISCARD) == D3D_OK);
        EXPECT(second == first && memcmp(second, quad, sizeof quad) == 0);
        memset(second, 0, sizeof quad);
        EXPECT(managed_vb->lpVtbl->Unlock(managed_vb) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x00ff00, 0);
        // Drawn while locked: what was written so far draws (blue now).
        EXPECT(managed_vb->lpVtbl->Lock(managed_vb, 0, 0, &second, 0) == D3D_OK);
        memcpy(second, quad, sizeof quad);
        if (clear(device, 0x000000) || set_tint(device, 0, 0, 1, 1)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x0000ff, 0);
        EXPECT(managed_vb->lpVtbl->Unlock(managed_vb) == D3D_OK);
        managed_vb->lpVtbl->Release(managed_vb);
        // Written past the range locked: a SYSTEMMEM buffer draws all of it, and a MANAGED one's first copy is whole.
        const D3DPOOL pools[2] = {D3DPOOL_SYSTEMMEM, D3DPOOL_MANAGED};
        for (int k = 0; k < 2; k++) {
            IDirect3DVertexBuffer9 *ranged = NULL;
            void *start = NULL;
            EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof quad, 0, 0, pools[k], &ranged, NULL) == D3D_OK);
            EXPECT(ranged->lpVtbl->Lock(ranged, 0, 4, &start, 0) == D3D_OK);
            memcpy(start, quad, sizeof quad);
            EXPECT(ranged->lpVtbl->Unlock(ranged) == D3D_OK);
            EXPECT(device->lpVtbl->SetStreamSource(device, 0, ranged, 0, sizeof(struct vertex)) == D3D_OK);
            if (clear(device, 0x000000)) return 1;
            EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
            if (read_back(device, pixels)) return 1;
            EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x0000ff, 0);
            ranged->lpVtbl->Release(ranged);
        }
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, vb, 0, sizeof(struct vertex)) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
        void *kept = NULL;
        EXPECT(vb->lpVtbl->Lock(vb, 0, 0, &kept, 0) == D3D_OK && memcmp(kept, quad, sizeof quad) == 0);
        EXPECT(vb->lpVtbl->Unlock(vb) == D3D_OK);
    }

    // Direct3D 9's pixel centres are at whole coordinates: a quad from -0.5 to 3.5 in x and y covers pixels 0
    // to 3 (a half-integer centre rule would give 0 to 2). Clip x = 2 * screen / 8 - 1: the quad's centre, at
    // screen 1.5, is -0.625, and its half width, 2 pixels, 0.5; clip y = 1 - 2 * screen / 8, its centre 0.625.
    if (clear(device, 0x000000) || set_tint(device, 1, 1, 1, 1)) return 1;
    if (set_transform(device, 0.5f, 0.5f, -0.625f, 0.625f, 0)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, 4, 4, 0xffffff, 0x000000);

    // An indexed draw of the quad's two triangles, from base vertex 4 (the red half-transparent quad), blended
    // as SRCALPHA, INVSRCALPHA over white: (1, 0.5, 0.5).
    if (clear(device, 0xffffff) || set_transform(device, 1, 1, 0, 0, 0)) return 1;
    EXPECT(device->lpVtbl->SetIndices(device, ib) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA) == D3D_OK);
    EXPECT(device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, 4, 0, 4, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    for (int i = 0; i < SIZE * SIZE; i++) EXPECT(near(pixels[i], 0xff7f7f));
    // BOTHSRCALPHA reads as SRCALPHA then INVSRCALPHA, whatever DESTBLEND says.
    if (clear(device, 0xffffff)) return 1;
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_BOTHSRCALPHA) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_ZERO) == D3D_OK);
    EXPECT(device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, 4, 0, 4, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    for (int i = 0; i < SIZE * SIZE; i++) EXPECT(near(pixels[i], 0xff7f7f));
    // BLENDFACTOR (green) times the white quad.
    if (clear(device, 0xffffff)) return 1;
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_BLENDFACTOR) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_BLENDFACTOR, 0xff00ff00) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x00ff00, 0);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, FALSE) == D3D_OK);

    // The stencil test: the left half writes reference 3 (through write mask 0x0f, from 0x33); a quad drawn
    // where the stencil, masked by 0x0f, EQUALs 3 colours that half alone.
    if (clear(device, 0x000000) || set_tint(device, 1, 0, 1, 1) || set_transform(device, 0.5f, 1, -0.5f, 0, 0)) return 1;
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_STENCILENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_STENCILREF, 0x33) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_STENCILWRITEMASK, 0x0f) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_STENCILPASS, D3DSTENCILOP_KEEP) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_STENCILFUNC, D3DCMP_EQUAL) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_STENCILREF, 0x03) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_STENCILMASK, 0x0f) == D3D_OK);
    if (set_tint(device, 0, 1, 1, 1) || set_transform(device, 1, 1, 0, 0, -0.25f)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, 4, SIZE, 0x00ffff, 0x000000);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_STENCILENABLE, FALSE) == D3D_OK);

    // The depth test (LESSEQUAL): a near green quad, then a far red one, which fails.
    if (clear(device, 0x000000) || set_tint(device, 0, 1, 0, 1) || set_transform(device, 1, 1, 0, 0, -0.25f)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (set_tint(device, 1, 0, 0, 1) || set_transform(device, 1, 1, 0, 0, 0.25f)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x00ff00, 0);
    // With ZENABLE off it draws over.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xff0000, 0);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_TRUE) == D3D_OK);
    // A NULL render target bounds no draw: depth written through a half-size NULL target reaches the whole depth
    // surface (the viewport set past the target), so the far red quad fails everywhere after.
    {
        IDirect3DSurface9 *null_target = NULL, *original = NULL;
        const D3DVIEWPORT9 whole = {0, 0, SIZE, SIZE, 0.0f, 1.0f};
        EXPECT(device->lpVtbl->CreateRenderTarget(device, SIZE / 2, SIZE / 2, (D3DFORMAT)MAKEFOURCC('N', 'U', 'L', 'L'),
            D3DMULTISAMPLE_NONE, 0, FALSE, &null_target, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->GetRenderTarget(device, 0, &original) == D3D_OK);
        if (clear(device, 0x000000)) return 1;
        EXPECT(device->lpVtbl->SetRenderTarget(device, 0, null_target) == D3D_OK);
        EXPECT(device->lpVtbl->SetViewport(device, &whole) == D3D_OK);
        if (set_transform(device, 1, 1, 0, 0, -0.25f)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderTarget(device, 0, original) == D3D_OK);
        if (set_transform(device, 1, 1, 0, 0, 0.25f)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x000000, 0);
        original->lpVtbl->Release(original);
        null_target->lpVtbl->Release(null_target);
    }

    // Culling: the default (CCW) culls counter-clockwise triangles. Mirrored in x, the quad's triangles wind
    // counter-clockwise: culled, then drawn with D3DCULL_NONE, and culled again with D3DCULL_CW unmirrored.
    if (clear(device, 0x000000) || set_tint(device, 1, 1, 1, 1) || set_transform(device, -1, 1, 0, 0, 0)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x000000, 0);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffffff, 0);
    if (clear(device, 0x000000) || set_transform(device, 1, 1, 0, 0, 0)) return 1;
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_CW) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x000000, 0);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_CCW) == D3D_OK);

    // The viewport (the right half's lower half) and the scissor test (columns 2 to 5).
    if (clear(device, 0x000000)) return 1;
    D3DVIEWPORT9 viewport = {4, 4, 4, 4, 0, 1};
    EXPECT(device->lpVtbl->SetViewport(device, &viewport) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 4, 4, 8, 8, 0xffffff, 0x000000);
    D3DVIEWPORT9 whole = {0, 0, SIZE, SIZE, 0, 1};
    EXPECT(device->lpVtbl->SetViewport(device, &whole) == D3D_OK);
    if (clear(device, 0x000000)) return 1;
    RECT scissor = {2, 0, 6, SIZE};
    EXPECT(device->lpVtbl->SetScissorRect(device, &scissor) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SCISSORTESTENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 2, 0, 6, SIZE, 0xffffff, 0x000000);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SCISSORTESTENABLE, FALSE) == D3D_OK);
    // MaxZ at or below MinZ maps depth to MinZ to MinZ + 0.001, as Windows: z 1 lands at 0.001 with both 0 (passing
    // GREATER against 0.0009, then LESS against 0.0011), and at 0.501 with 0.5 and 0.
    {
        const float minimum[2] = {0, 0.5f};
        for (int c = 0; c < 2; c++) {
            D3DVIEWPORT9 flat = {0, 0, SIZE, SIZE, minimum[c], 0};
            EXPECT(device->lpVtbl->SetViewport(device, &flat) == D3D_OK);
            if (set_tint(device, 1, 1, 1, 1) || set_transform(device, 1, 1, 0, 0, 0.5f)) return 1;
            EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_GREATER) == D3D_OK);
            EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, minimum[c] + 0.0009f, 0) == D3D_OK);
            EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
            if (read_back(device, pixels)) return 1;
            EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffffff, 0);
            EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_LESS) == D3D_OK);
            EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, minimum[c] + 0.0011f, 0) == D3D_OK);
            EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
            if (read_back(device, pixels)) return 1;
            EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffffff, 0);
        }
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_LESSEQUAL) == D3D_OK);
        EXPECT(device->lpVtbl->SetViewport(device, &whole) == D3D_OK);
        if (set_transform(device, 1, 1, 0, 0, 0)) return 1;
    }

    // Triangle fans (drawn as lists): the quad's corners in fan order from a vertex buffer, through an index
    // buffer, and from program memory.
    const struct vertex fan[4] = {{-1, 1, 0.5f, 1, 0xffffffff}, {1, 1, 0.5f, 1, 0xffffffff}, {1, -1, 0.5f, 1, 0xffffffff},
        {-1, -1, 0.5f, 1, 0xffffffff}};
    IDirect3DVertexBuffer9 *fan_vb = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof fan, 0, 0, D3DPOOL_DEFAULT, &fan_vb, NULL) == D3D_OK);
    EXPECT(fan_vb->lpVtbl->Lock(fan_vb, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, fan, sizeof fan);
    EXPECT(fan_vb->lpVtbl->Unlock(fan_vb) == D3D_OK);
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, fan_vb, 0, sizeof(struct vertex)) == D3D_OK);
    if (clear(device, 0x000000) || set_tint(device, 1, 1, 0, 1)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLEFAN, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffff00, 0);
    // The first triangle alone: the upper right half (pixels on or above the diagonal from (0,0)).
    if (clear(device, 0x000000)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLEFAN, 0, 1) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT(pixels[0 * SIZE + 7] == 0xffff00 && pixels[7 * SIZE + 0] == 0x000000);
    const WORD fan_indices[6] = {9, 3, 0, 1, 2, 9};
    IDirect3DIndexBuffer9 *fan_ib = NULL;
    EXPECT(device->lpVtbl->CreateIndexBuffer(device, sizeof fan_indices, 0, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &fan_ib, NULL) == D3D_OK);
    EXPECT(fan_ib->lpVtbl->Lock(fan_ib, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, fan_indices, sizeof fan_indices);
    EXPECT(fan_ib->lpVtbl->Unlock(fan_ib) == D3D_OK);
    EXPECT(device->lpVtbl->SetIndices(device, fan_ib) == D3D_OK);
    // Indices 1 to 4 of the buffer are the fan 3, 0, 1, 2: the quad again, from its lower left corner.
    if (clear(device, 0x000000) || set_tint(device, 0, 1, 1, 1)) return 1;
    EXPECT(device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLEFAN, 0, 0, 4, 1, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x00ffff, 0);
    // A 16-bit strip whose indices include 0xFFFF draws whole (Direct3D 9 never restarts strips; Metal would): 65532,
    // 65533, 65535 and 65534 with base vertex -65532 are the quad's 0, 1, 3 and 2. Then the same from user pointers,
    // over 65536 vertices.
    {
        const WORD high[4] = {65532, 65533, 65535, 65534};
        IDirect3DIndexBuffer9 *high_ib = NULL;
        EXPECT(device->lpVtbl->CreateIndexBuffer(device, sizeof high, 0, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &high_ib, NULL) == D3D_OK);
        EXPECT(high_ib->lpVtbl->Lock(high_ib, 0, 0, &data, 0) == D3D_OK);
        memcpy(data, high, sizeof high);
        EXPECT(high_ib->lpVtbl->Unlock(high_ib) == D3D_OK);
        EXPECT(device->lpVtbl->SetIndices(device, high_ib) == D3D_OK);
        if (clear(device, 0x000000) || set_tint(device, 1, 1, 0, 1)) return 1;
        EXPECT(device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLESTRIP, -65532, 65532, 4, 0, 2) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffff00, 0);
        EXPECT(device->lpVtbl->SetIndices(device, fan_ib) == D3D_OK);
        high_ib->lpVtbl->Release(high_ib);
        struct vertex *many = calloc(65536, sizeof *many);
        EXPECT(many != NULL);
        many[65532] = fan[0];
        many[65533] = fan[1];
        many[65534] = fan[2];
        many[65535] = fan[3];
        if (clear(device, 0x000000) || set_tint(device, 0, 1, 0, 1)) return 1;
        EXPECT(device->lpVtbl->DrawIndexedPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 65532, 4, 2, high, D3DFMT_INDEX16, many, sizeof *many) == D3D_OK);
        free(many);
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x00ff00, 0);
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, fan_vb, 0, sizeof(struct vertex)) == D3D_OK);
        EXPECT(device->lpVtbl->SetIndices(device, fan_ib) == D3D_OK);
    }
    // Draws that bring more than a transient ring slice holds (1 MiB), as Irrlicht's terrain does: in one pass two lists,
    // each 100,000 vertices and 400,002 indices of the same program memory, rewritten between them, the left half red
    // and the right half green; then a fan of 100,000 triangles. All but the last triangles have no area.
    {
        const DWORD vertices = 100000, indices = 400002, corners[6] = {0, 1, 2, 2, 1, 3};
        struct vertex *many = calloc(vertices, sizeof *many);
        DWORD *wide = calloc(indices, sizeof *wide);
        EXPECT(many != NULL && wide != NULL);
        for (int k = 0; k < 6; k++) wide[indices - 6 + k] = vertices - 4 + corners[k];
        if (clear(device, 0x000000) || set_tint(device, 1, 1, 1, 1)) return 1;
        for (int half = 0; half < 2; half++) {
            for (int k = 0; k < 4; k++) {
                many[vertices - 4 + k] = quad[k];
                many[vertices - 4 + k].color = half ? 0xff00ff00 : 0xffff0000;
            }
            if (set_transform(device, 0.5f, 1, half ? 0.5f : -0.5f, 0, 0)) return 1;
            EXPECT(device->lpVtbl->DrawIndexedPrimitiveUP(device, D3DPT_TRIANGLELIST, 0, vertices, indices / 3, wide, D3DFMT_INDEX32,
                many, sizeof *many) == D3D_OK);
        }
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE / 2, SIZE, 0xff0000, 0x00ff00);
        for (DWORD k = 0; k < vertices; k++) many[k] = fan[k == 0 ? 0 : k + 2 < vertices ? 1 : k + 3 - vertices + 1];
        if (clear(device, 0x000000) || set_transform(device, 1, 1, 0, 0, 0)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLEFAN, vertices - 2, many, sizeof *many) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffffff, 0);
        free(many);
        free(wide);
    }
    // A user-pointer fan, then a user-pointer strip; each leaves stream 0 unbound.
    if (clear(device, 0x000000) || set_tint(device, 1, 0, 1, 1)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLEFAN, 2, fan, sizeof(struct vertex)) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xff00ff, 0);
    IDirect3DVertexBuffer9 *stream0 = (IDirect3DVertexBuffer9 *)1;
    UINT stream_offset = 1, stream_stride = 1;
    EXPECT(device->lpVtbl->GetStreamSource(device, 0, &stream0, &stream_offset, &stream_stride) == D3D_OK && stream0 == NULL &&
        stream_offset == 0 && stream_stride == 0);
    if (clear(device, 0x000000) || set_tint(device, 1, 1, 1, 1) || set_transform(device, 0.5f, 1, -0.5f, 0, 0)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(struct vertex)) == D3D_OK);
    // DrawIndexedPrimitiveUP: the red half-transparent quad (vertices 4 to 7) on the right half, its indices
    // reading vertices from 4, blended over the white left half's draw: the right half (0.5, 0, 0).
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA) == D3D_OK);
    const WORD up_indices[6] = {4, 5, 6, 6, 5, 7};
    if (set_transform(device, 0.5f, 1, 0.5f, 0, 0)) return 1;
    EXPECT(device->lpVtbl->DrawIndexedPrimitiveUP(device, D3DPT_TRIANGLELIST, 4, 4, 2, up_indices, D3DFMT_INDEX16, quad,
        sizeof(struct vertex)) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, FALSE) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT(pixels[3 * SIZE + 1] == 0xffffff && near(pixels[3 * SIZE + 6], 0x800000));
    IDirect3DIndexBuffer9 *bound_ib = (IDirect3DIndexBuffer9 *)1;
    EXPECT(device->lpVtbl->GetIndices(device, &bound_ib) == D3D_OK && bound_ib == NULL);
    // A bound stream draws again after them.
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, vb, 0, sizeof(struct vertex)) == D3D_OK);
    if (clear(device, 0x000000) || set_transform(device, 1, 1, 0, 0, 0)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffffff, 0);
    // One pass of user-pointer draws and a bound one (draw.yugo's user-pointer run), each user-pointer draw's vertices
    // their own colour (the tint white): two fans of one stride (the run appended to, each drawn from its own first
    // vertex; the fan pattern bound once), a strip of another stride (a new run), the bound stream's quad (white,
    // tinted yellow), and a fan again: magenta top left (over red), green top right, blue bottom left, yellow bottom
    // right.
    {
        struct vertex red[4], green[4], magenta[4];
        struct wide_vertex { struct vertex v; float pad[3]; } blue[4];
        for (int k = 0; k < 4; k++) {
            red[k] = green[k] = magenta[k] = fan[k];
            red[k].color = 0xffff0000;
            green[k].color = 0xff00ff00;
            magenta[k].color = 0xffff00ff;
            blue[k].v = quad[k];
            blue[k].v.color = 0xff0000ff;
            blue[k].pad[0] = blue[k].pad[1] = blue[k].pad[2] = 0;
        }
        if (clear(device, 0x000000) || set_tint(device, 1, 1, 1, 1)) return 1;
        if (set_transform(device, 0.5f, 0.5f, -0.5f, 0.5f, 0)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLEFAN, 2, red, sizeof red[0]) == D3D_OK);
        if (set_transform(device, 0.5f, 0.5f, 0.5f, 0.5f, 0)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLEFAN, 2, green, sizeof green[0]) == D3D_OK);
        if (set_transform(device, 0.5f, 0.5f, -0.5f, -0.5f, 0)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, blue, sizeof blue[0]) == D3D_OK);
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, vb, 0, sizeof(struct vertex)) == D3D_OK);
        if (set_transform(device, 0.5f, 0.5f, 0.5f, -0.5f, 0) || set_tint(device, 1, 1, 0, 1)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
        if (set_transform(device, 0.5f, 0.5f, -0.5f, 0.5f, 0) || set_tint(device, 1, 1, 1, 1)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLEFAN, 2, magenta, sizeof magenta[0]) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        const int q = SIZE / 4;
        const uint32_t got[4] = {pixels[q * SIZE + q], pixels[q * SIZE + 3 * q], pixels[3 * q * SIZE + q], pixels[3 * q * SIZE + 3 * q]};
        if (got[0] != 0xff00ff || got[1] != 0x00ff00 || got[2] != 0x0000ff || got[3] != 0xffff00)
            fprintf(stderr, "quarters %06x %06x %06x %06x\n", got[0], got[1], got[2], got[3]);
        EXPECT(got[0] == 0xff00ff && got[1] == 0x00ff00 && got[2] == 0x0000ff && got[3] == 0xffff00);
        if (set_transform(device, 1, 1, 0, 0, 0)) return 1;
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, vb, 0, sizeof(struct vertex)) == D3D_OK);
    }
    // Two draws in one pass with only shader constants set between them (no other state): the second draws with
    // them, though nothing else changed (draw.yugo's `ready` skips preparing only when nothing did).
    {
        if (clear(device, 0x000000)) return 1;
        if (set_transform(device, 0.5f, 1, -0.5f, 0, 0) || set_tint(device, 1, 0, 0, 1)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
        if (set_transform(device, 0.5f, 1, 0.5f, 0, 0) || set_tint(device, 0, 1, 0, 1)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE / 2, SIZE, 0xff0000, 0x00ff00);
        if (set_transform(device, 1, 1, 0, 0, 0)) return 1;
    }
    fan_ib->lpVtbl->Release(fan_ib);
    fan_vb->lpVtbl->Release(fan_vb);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);

    // The color write mask: green alone written over white's other channels.
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    if (clear(device, 0xff00ff) || set_tint(device, 0, 1, 0, 1)) return 1;
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_GREEN) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 2) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffffff, 0);
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3D_OK);

    ib->lpVtbl->Release(ib);
    vb->lpVtbl->Release(vb);
    declaration->lpVtbl->Release(declaration);
    EXPECT(vs->lpVtbl->Release(vs) == 0 && ps->lpVtbl->Release(ps) == 0);
    EXPECT(device->lpVtbl->Release(device) == 0);
    free(vs_code);
    free(ps_code);
    return 0;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d9";
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    EXPECT(d3d != NULL);
    if (run(d3d, window, directory, D3DCREATE_HARDWARE_VERTEXPROCESSING)) return 1;
    if (run(d3d, window, directory, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED)) return 1;
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 draws: ok\n");
    return 0;
}
