// Tezhip's Direct3D 9 fixed-function pipeline: draws without shaders, through programs
// generated from the state. Pre-transformed positions at Direct3D 9's pixel centres; untransformed positions
// through World x View x Projection; LIGHTING with no lights (black); texture stages: MODULATE of the texture
// and diffuse colour (and of no texture, read as white), SELECTARG2, TFACTOR, ADD, BLENDDIFFUSEALPHA, a second
// stage and RESULTARG TEMP; and the state calls (transforms, MultiplyTransform, texture stage states).
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 8

struct tl_vertex { float x, y, z, rhw; DWORD color; float u, v; };
struct xyz_vertex { float x, y, z; DWORD color; };
#define TL_FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)
#define XYZ_FVF (D3DFVF_XYZ | D3DFVF_DIFFUSE)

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

static int near(uint32_t got, uint32_t want) {
    for (int shift = 0; shift < 24; shift += 8) {
        int a = (int)((got >> shift) & 0xff), b = (int)((want >> shift) & 0xff);
        if (a - b > 1 || b - a > 1) return 0;
    }
    return 1;
}

// Every pixel of [x0, x1) by [y0, y1) is `inside` (within 1 a channel), every other `outside`.
static int expect_rect(const uint32_t *pixels, int x0, int y0, int x1, int y1, uint32_t inside, uint32_t outside, int line) {
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++) {
            uint32_t want = x >= x0 && x < x1 && y >= y0 && y < y1 ? inside : outside;
            if (!near(pixels[y * SIZE + x], want)) {
                fprintf(stderr, "line %d: pixel (%d, %d) is %06x, expected %06x\n", line, x, y, pixels[y * SIZE + x], want);
                return 1;
            }
        }
    return 0;
}
#define EXPECT_RECT(pixels, x0, y0, x1, y1, inside, outside) EXPECT(expect_rect(pixels, x0, y0, x1, y1, inside, outside, __LINE__) == 0)

// A pre-transformed quad from (x0, y0) to (x1, y1) in pixels, of `color`, texture coordinates 0 to 1.
static int quad(IDirect3DDevice9 *device, float x0, float y0, float x1, float y1, DWORD color) {
    const struct tl_vertex v[4] = {{x0, y0, 0.5f, 1, color, 0, 0}, {x1, y0, 0.5f, 1, color, 1, 0}, {x0, y1, 0.5f, 1, color, 0, 1},
        {x1, y1, 0.5f, 1, color, 1, 1}};
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]) == D3D_OK);
    return 0;
}

static int clear(IDirect3DDevice9 *device, D3DCOLOR color) {
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, color, 1.0f, 0) == D3D_OK);
    return 0;
}

static int stage(IDirect3DDevice9 *device, DWORD index, DWORD op, DWORD arg1, DWORD arg2, DWORD alpha_op) {
    EXPECT(device->lpVtbl->SetTextureStageState(device, index, D3DTSS_COLOROP, op) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, index, D3DTSS_COLORARG1, arg1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, index, D3DTSS_COLORARG2, arg2) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, index, D3DTSS_ALPHAOP, alpha_op) == D3D_OK);
    return 0;
}

static int run(IDirect3D9 *d3d, HWND window, DWORD flags) {
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = SIZE;
    parameters.BackBufferHeight = SIZE;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, flags, &parameters, &device) == D3D_OK);
    uint32_t pixels[SIZE * SIZE];

    // State calls: transforms start as identities, MultiplyTransform multiplies the transform by the matrix,
    // texture stage states start as Direct3D 9's.
    D3DMATRIX matrix, got;
    EXPECT(device->lpVtbl->GetTransform(device, D3DTS_WORLD, &got) == D3D_OK && got._11 == 1 && got._12 == 0 && got._44 == 1);
    memset(&matrix, 0, sizeof matrix);
    matrix._11 = 2; matrix._22 = 3; matrix._33 = 1; matrix._44 = 1; matrix._41 = 5;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_VIEW, &matrix) == D3D_OK);
    EXPECT(device->lpVtbl->MultiplyTransform(device, D3DTS_VIEW, &matrix) == D3D_OK);
    EXPECT(device->lpVtbl->GetTransform(device, D3DTS_VIEW, &got) == D3D_OK && got._11 == 4 && got._22 == 9 && got._41 == 15);
    D3DMATRIX identity;
    memset(&identity, 0, sizeof identity);
    identity._11 = identity._22 = identity._33 = identity._44 = 1;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_VIEW, &identity) == D3D_OK);
    // While a state block records, MultiplyTransform changes the device's transform and is not recorded.
    {
        IDirect3DStateBlock9 *block = NULL;
        EXPECT(device->lpVtbl->BeginStateBlock(device) == D3D_OK);
        EXPECT(device->lpVtbl->MultiplyTransform(device, D3DTS_VIEW, &matrix) == D3D_OK);
        EXPECT(device->lpVtbl->EndStateBlock(device, &block) == D3D_OK);
        EXPECT(device->lpVtbl->GetTransform(device, D3DTS_VIEW, &got) == D3D_OK && got._11 == 2 && got._41 == 5);
        EXPECT(device->lpVtbl->SetTransform(device, D3DTS_VIEW, &identity) == D3D_OK);
        EXPECT(block->lpVtbl->Apply(block) == D3D_OK);
        EXPECT(device->lpVtbl->GetTransform(device, D3DTS_VIEW, &got) == D3D_OK && got._11 == 1 && got._41 == 0);
        block->lpVtbl->Release(block);
    }
    DWORD value = 0;
    EXPECT(device->lpVtbl->GetTextureStageState(device, 0, D3DTSS_COLOROP, &value) == D3D_OK && value == D3DTOP_MODULATE);
    EXPECT(device->lpVtbl->GetTextureStageState(device, 1, D3DTSS_COLOROP, &value) == D3D_OK && value == D3DTOP_DISABLE);
    EXPECT(device->lpVtbl->GetTextureStageState(device, 3, D3DTSS_TEXCOORDINDEX, &value) == D3D_OK && value == 3);

    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    // Pre-transformed vertices with stage 0's MODULATE of no texture (white) by the diffuse colour: a quad
    // from -0.5 to 3.5 covers pixels 0 to 3, Direct3D 9's centres being whole coordinates.
    EXPECT(device->lpVtbl->SetFVF(device, TL_FVF) == D3D_OK);
    if (clear(device, 0x000000) || quad(device, -0.5f, -0.5f, 3.5f, 3.5f, 0xff00ff00)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, 4, 4, 0x00ff00, 0x000000);
    // An rhw of 0 draws as 1, as Windows draws it.
    {
        const float l = -0.5f, r = SIZE - 0.5f;
        const struct tl_vertex v[4] = {{l, l, 0.5f, 0, 0xff0000ff, 0, 0}, {r, l, 0.5f, 0, 0xff0000ff, 1, 0}, {l, r, 0.5f, 0, 0xff0000ff, 0, 1},
            {r, r, 0.5f, 0, 0xff0000ff, 1, 1}};
        if (clear(device, 0x000000)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x0000ff, 0);
    }
    // A viewport past the render target is taken: with (0, 0, 2 SIZE, 2 SIZE), the quad from (-1, 0) to (0, 1) in
    // clip space, the viewport's top left quarter, covers the whole target.
    {
        D3DVIEWPORT9 big = {0, 0, 2 * SIZE, 2 * SIZE, 0, 1}, normal = {0, 0, SIZE, SIZE, 0, 1};
        EXPECT(device->lpVtbl->SetViewport(device, &big) == D3D_OK);
        D3DVIEWPORT9 got_viewport;
        EXPECT(device->lpVtbl->GetViewport(device, &got_viewport) == D3D_OK && got_viewport.Width == 2 * SIZE);
        struct { float x, y, z; DWORD color; } q[4] = {{-1, 1, 0.5f, 0xffff00ff}, {0, 1, 0.5f, 0xffff00ff}, {-1, 0, 0.5f, 0xffff00ff},
            {0, 0, 0.5f, 0xffff00ff}};
        EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
        if (clear(device, 0x000000)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xff00ff, 0);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, TRUE) == D3D_OK);
        EXPECT(device->lpVtbl->SetViewport(device, &normal) == D3D_OK);
        EXPECT(device->lpVtbl->SetFVF(device, TL_FVF) == D3D_OK);
    }
    // Flat shading: each triangle of a strip takes its first vertex's colour (the second triangle's first vertex is
    // the strip's second: green); Gouraud shading interpolates.
    {
        const float l = -0.5f, r = SIZE - 0.5f;
        const struct tl_vertex strip[4] = {{l, r, 0.5f, 1, 0xffff0000, 0, 0}, {l, l, 0.5f, 1, 0xff00ff00, 0, 0}, {r, r, 0.5f, 1, 0xff0000ff, 0, 0},
            {r, l, 0.5f, 1, 0xffffffff, 0, 0}};
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SHADEMODE, D3DSHADE_FLAT) == D3D_OK);
        if (clear(device, 0x000000)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, strip, sizeof strip[0]) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT(pixels[(SIZE - 2) * SIZE + 1] == 0xff0000 && pixels[1 * SIZE + SIZE - 2] == 0x00ff00);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SHADEMODE, D3DSHADE_GOURAUD) == D3D_OK);
        if (clear(device, 0x000000)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, strip, sizeof strip[0]) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT(pixels[(SIZE - 2) * SIZE + 1] != 0xff0000 && pixels[1 * SIZE + SIZE - 2] != 0x00ff00);
    }
    // Pre-transformed vertices pass their elements through to a Shader Model 3 pixel shader's inputs of their usage:
    // a NORMAL (0.25, 0.5, 0.75) and a BLENDWEIGHT (0.75, 0.5, 0.25) read by usage.
    {
        static const D3DVERTEXELEMENT9 elements[] = {{0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITIONT, 0},
            {0, 16, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
            {0, 32, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BLENDWEIGHT, 0}, D3DDECL_END()};
        static const DWORD normal_ps[] = {0xffff0300, 0x0200001f, 0x80000003, 0x900f0000, 0x02000001, 0x800f0800, 0x90e40000, 0x0000ffff};
        static const DWORD weight_ps[] = {0xffff0300, 0x0200001f, 0x80000001, 0x900f0000, 0x02000001, 0x800f0800, 0x90e40000, 0x0000ffff};
        const float l = -0.5f, r = SIZE - 0.5f;
        const struct { float x, y, z, rhw; float n[4]; float w[4]; } q[4] = {
            {l, l, 0.5f, 1, {0.25f, 0.5f, 0.75f, 1}, {0.75f, 0.5f, 0.25f, 1}}, {r, l, 0.5f, 1, {0.25f, 0.5f, 0.75f, 1}, {0.75f, 0.5f, 0.25f, 1}},
            {l, r, 0.5f, 1, {0.25f, 0.5f, 0.75f, 1}, {0.75f, 0.5f, 0.25f, 1}}, {r, r, 0.5f, 1, {0.25f, 0.5f, 0.75f, 1}, {0.75f, 0.5f, 0.25f, 1}}};
        IDirect3DVertexDeclaration9 *declaration = NULL;
        IDirect3DPixelShader9 *by_normal = NULL, *by_weight = NULL;
        EXPECT(device->lpVtbl->CreateVertexDeclaration(device, elements, &declaration) == D3D_OK);
        EXPECT(device->lpVtbl->CreatePixelShader(device, normal_ps, &by_normal) == D3D_OK);
        EXPECT(device->lpVtbl->CreatePixelShader(device, weight_ps, &by_weight) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexDeclaration(device, declaration) == D3D_OK);
        EXPECT(device->lpVtbl->SetPixelShader(device, by_normal) == D3D_OK);
        if (clear(device, 0x000000)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT(near(pixels[SIZE + 1], 0x4080bf));
        EXPECT(device->lpVtbl->SetPixelShader(device, by_weight) == D3D_OK);
        if (clear(device, 0x000000)) return 1;
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        if (read_back(device, pixels)) return 1;
        EXPECT(near(pixels[SIZE + 1], 0xbf8040));
        EXPECT(device->lpVtbl->SetPixelShader(device, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->SetFVF(device, TL_FVF) == D3D_OK);
        by_normal->lpVtbl->Release(by_normal);
        by_weight->lpVtbl->Release(by_weight);
        declaration->lpVtbl->Release(declaration);
    }
    // Pre-transformed vertices skip a vertex shader bound (here one passing positions through as clip space).
    static const DWORD passing_vs[] = {0xfffe0101, 0x0000001f, 0x80000000, 0x900f0000, 0x0000001f, 0x8000000a, 0x900f0001,
        0x00000001, 0xc00f0000, 0x90e40000, 0x00000001, 0xd00f0000, 0x90e40001, 0x0000ffff};
    IDirect3DVertexShader9 *passing = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, passing_vs, &passing) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, passing) == D3D_OK);
    if (clear(device, 0x000000) || quad(device, -0.5f, -0.5f, 3.5f, 3.5f, 0xff00ff00)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, 4, 4, 0x00ff00, 0x000000);
    EXPECT(device->lpVtbl->SetVertexShader(device, NULL) == D3D_OK);
    passing->lpVtbl->Release(passing);
    // Untextured, stage 0's alpha (SELECTARG1 of TEXTURE) selects the current alpha, the diffuse 0x80: an alpha
    // test of GREATER than 0x90 discards the quad, of LESS keeps it.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHATESTENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAREF, 0x90) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAFUNC, D3DCMP_GREATER) == D3D_OK);
    if (clear(device, 0x000000) || quad(device, -0.5f, -0.5f, 3.5f, 3.5f, 0x8000ff00)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, 4, 4, 0x000000, 0x000000);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAFUNC, D3DCMP_LESS) == D3D_OK);
    if (clear(device, 0x000000) || quad(device, -0.5f, -0.5f, 3.5f, 3.5f, 0x8000ff00)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, 4, 4, 0x00ff00, 0x000000);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHATESTENABLE, FALSE) == D3D_OK);
    // Depth past [0, 1] clips only while the depth test is on: without a depth surface (ZENABLE's default here)
    // a quad from z -0.5 to 1.5 draws whole; with one, its ends clip.
    const struct tl_vertex deep[4] = {{-0.5f, -0.5f, -0.5f, 1, 0xff0000ff, 0, 0}, {SIZE - 0.5f, -0.5f, 1.5f, 1, 0xff0000ff, 1, 0},
        {-0.5f, SIZE - 0.5f, -0.5f, 1, 0xff0000ff, 0, 1}, {SIZE - 0.5f, SIZE - 0.5f, 1.5f, 1, 0xff0000ff, 1, 1}};
    if (clear(device, 0x000000)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, deep, sizeof deep[0]) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x0000ff, 0);
    IDirect3DSurface9 *depth_surface = NULL;
    EXPECT(device->lpVtbl->CreateDepthStencilSurface(device, SIZE, SIZE, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &depth_surface, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetDepthStencilSurface(device, depth_surface) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_ALWAYS) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, deep, sizeof deep[0]) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT(pixels[0] == 0 && pixels[SIZE - 1] == 0 && near(pixels[SIZE / 2], 0x0000ff));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    if (clear(device, 0x000000)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, deep, sizeof deep[0]) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x0000ff, 0);
    // DEPTHBIAS moves the depth the test sees: a blue quad at the red one's depth passes LESS biased toward the eye,
    // and fails biased away.
    const struct tl_vertex red_quad[4] = {{-0.5f, -0.5f, 0.5f, 1, 0xffff0000, 0, 0}, {SIZE - 0.5f, -0.5f, 0.5f, 1, 0xffff0000, 1, 0},
        {-0.5f, SIZE - 0.5f, 0.5f, 1, 0xffff0000, 0, 1}, {SIZE - 0.5f, SIZE - 0.5f, 0.5f, 1, 0xffff0000, 1, 1}};
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_LESS) == D3D_OK);
    for (int toward = 0; toward < 2; toward++) {
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DEPTHBIAS, 0) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, red_quad, sizeof red_quad[0]) == D3D_OK);
        float bias = toward ? -0.01f : 0.01f;
        DWORD bias_word;
        memcpy(&bias_word, &bias, 4);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DEPTHBIAS, bias_word) == D3D_OK);
        if (quad(device, -0.5f, -0.5f, SIZE - 0.5f, SIZE - 0.5f, 0xff0000ff)) return 1;
        if (read_back(device, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, toward ? 0x0000ff : 0xff0000, 0);
    }
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DEPTHBIAS, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetDepthStencilSurface(device, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_LESSEQUAL) == D3D_OK);
    depth_surface->lpVtbl->Release(depth_surface);

    // A texture (yellow) modulated by the diffuse colour (1, 0.5, 1): (1, 0.5, 0).
    IDirect3DTexture9 *texture = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, NULL) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(texture->lpVtbl->LockRect(texture, 0, &locked, NULL, 0) == D3D_OK);
    *(uint32_t *)locked.pBits = 0x80ffff00;
    EXPECT(texture->lpVtbl->UnlockRect(texture, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)texture) == D3D_OK);
    if (clear(device, 0x000000) || quad(device, 0, 0, SIZE, SIZE, 0xffff80ff)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xff8000, 0);
    // SELECTARG2 takes the diffuse colour; TFACTOR in SELECTARG1 the texture factor.
    if (stage(device, 0, D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1)) return 1;
    if (clear(device, 0x000000) || quad(device, 0, 0, SIZE, SIZE, 0xff0000ff)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x0000ff, 0);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_TEXTUREFACTOR, 0xff336699) == D3D_OK);
    if (stage(device, 0, D3DTOP_SELECTARG1, D3DTA_TFACTOR, D3DTA_DIFFUSE, D3DTOP_SELECTARG1)) return 1;
    if (clear(device, 0x000000) || quad(device, 0, 0, SIZE, SIZE, 0xff0000ff)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x336699, 0);
    // ADD of the texture and diffuse (clamped): yellow + (0, 0, 0.5) = (1, 1, 0.5).
    if (stage(device, 0, D3DTOP_ADD, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1)) return 1;
    if (clear(device, 0x000000) || quad(device, 0, 0, SIZE, SIZE, 0xff000080)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffff80, 0);
    // BLENDDIFFUSEALPHA: texture x diffuse alpha + diffuse x (1 - alpha), alpha 0.5: yellow and blue halved.
    if (stage(device, 0, D3DTOP_BLENDDIFFUSEALPHA, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1)) return 1;
    if (clear(device, 0x000000) || quad(device, 0, 0, SIZE, SIZE, 0x800000ff)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x80807f, 0);
    // Two stages: stage 0 the texture into TEMP (RESULTARG), stage 1 the diffuse colour times TEMP.
    if (stage(device, 0, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1)) return 1;
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_RESULTARG, D3DTA_TEMP) == D3D_OK);
    if (stage(device, 1, D3DTOP_MODULATE, D3DTA_TEMP, D3DTA_DIFFUSE, D3DTOP_SELECTARG1)) return 1;
    if (clear(device, 0x000000) || quad(device, 0, 0, SIZE, SIZE, 0xff00ffff)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x00ff00, 0);
    if (stage(device, 1, D3DTOP_DISABLE, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_DISABLE)) return 1;
    // A RESULTARG that only ends in TEMP's bits is CURRENT (an old game's stray value): the texture shows.
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_RESULTARG, 0x5f737365) == D3D_OK);
    if (clear(device, 0x000000) || quad(device, 0, 0, SIZE, SIZE, 0xff0000ff)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffff00, 0);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_RESULTARG, D3DTA_CURRENT) == D3D_OK);
    if (stage(device, 0, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SELECTARG1)) return 1;
    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);

    // Untransformed positions through the transforms: World scales the quad to the left half.
    EXPECT(device->lpVtbl->SetFVF(device, XYZ_FVF) == D3D_OK);
    D3DMATRIX world;
    memset(&world, 0, sizeof world);
    world._11 = 0.5f; world._22 = 1; world._33 = 1; world._44 = 1; world._41 = -0.5f;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLD, &world) == D3D_OK);
    const struct xyz_vertex strip[4] = {{-1, 1, 0.5f, 0xffff0000}, {1, 1, 0.5f, 0xffff0000}, {-1, -1, 0.5f, 0xffff0000}, {1, -1, 0.5f, 0xffff0000}};
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    // LIGHTING is on by default: with no lights, black.
    if (clear(device, 0xffffff)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, strip, sizeof strip[0]) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, 4, SIZE, 0x000000, 0xffffff);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    if (clear(device, 0x000000)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, strip, sizeof strip[0]) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, 4, SIZE, 0xff0000, 0x000000);
    // Projection moves it to the right half.
    D3DMATRIX projection = identity;
    projection._41 = 1;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_PROJECTION, &projection) == D3D_OK);
    if (clear(device, 0x000000)) return 1;
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, strip, sizeof strip[0]) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_RECT(pixels, 4, 0, SIZE, SIZE, 0xff0000, 0x000000);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);

    EXPECT(texture->lpVtbl->Release(texture) == 0);
    EXPECT(device->lpVtbl->Release(device) == 0);
    return 0;
}

int main(void) {
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    EXPECT(d3d != NULL);
    if (run(d3d, window, D3DCREATE_HARDWARE_VERTEXPROCESSING)) return 1;
    if (run(d3d, window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED)) return 1;
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 fixed function: ok\n");
    return 0;
}
