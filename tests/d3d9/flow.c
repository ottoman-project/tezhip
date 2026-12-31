// Tezhip's Direct3D 9 flow control: tests/d3d9/flow.ps.d3dbc (tests/d3d9/asm9.py), a ps_3_0
// program summing c0-c7 over loop aL, i0 (relative addressing by aL), flipping by b0 (if), setting green by
// if_gt, adding to blue in rep i1 (defi) and in a rep left by break_ge, writing alpha by a predicated mov
// (setp_lt), and adding to red in a subroutine (call). Integer and boolean constants come from
// SetPixelShaderConstantI and SetPixelShaderConstantB, copied after the float rows.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 4

static DWORD *load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    size_t size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    DWORD *bytes = malloc(size);
    if (fread(bytes, 1, size, f) != size) { free(bytes); bytes = NULL; }
    fclose(f);
    return bytes;
}

struct vertex { float x, y, z, w; DWORD color; };

// Draws the quad in `color` and reads pixel (1, 1) as 0x00RRGGBB.
static int draw(IDirect3DDevice9 *device, DWORD color, uint32_t *pixel) {
    const struct vertex quad[4] = {{-1, 1, 0.5f, 1, color}, {1, 1, 0.5f, 1, color}, {-1, -1, 0.5f, 1, color}, {1, -1, 0.5f, 1, color}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0x00000000, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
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

static int near(uint32_t got, uint32_t want, int line) {
    for (int shift = 0; shift < 24; shift += 8) {
        int a = (int)((got >> shift) & 0xff), b = (int)((want >> shift) & 0xff);
        if (a - b > 2 || b - a > 2) {
            fprintf(stderr, "line %d: pixel %06x, expected %06x\n", line, got, want);
            return 0;
        }
    }
    return 1;
}
#define EXPECT_PIXEL(got, want) EXPECT(near(got, want, __LINE__))

static int run(IDirect3D9 *d3d, HWND window, const char *directory) {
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
    char path[1024];
    snprintf(path, sizeof path, "%s/draws.vs_main.d3dbc", directory);
    DWORD *vs_code = load(path);
    snprintf(path, sizeof path, "%s/flow.ps.d3dbc", directory);
    DWORD *ps_code = load(path);
    EXPECT(vs_code && ps_code);
    IDirect3DVertexShader9 *vs = NULL;
    IDirect3DPixelShader9 *ps = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs_code, &vs) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_code, &ps) == D3D_OK);
    // Constant registers past the model's range are refused: vs c256, ps_3_0 c224, ps_2_0 booleans.
    {
        static const DWORD vs_c255[] = {0xfffe0200, 0x02000001, 0xc00f0000, 0xa0e400ff, 0x0000ffff};
        static const DWORD vs_c256[] = {0xfffe0200, 0x02000001, 0xc00f0000, 0xa0e40100, 0x0000ffff};
        static const DWORD ps_c223[] = {0xffff0300, 0x02000001, 0x800f0800, 0xa0e400df, 0x0000ffff};
        static const DWORD ps_c224[] = {0xffff0300, 0x02000001, 0x800f0800, 0xa0e400e0, 0x0000ffff};
        static const DWORD ps_2_b0[] = {0xffff0200, 0x01000028, 0xe0e40800, 0x02000001, 0x800f0800, 0xa0e40000, 0x0000002b, 0x0000ffff};
        IDirect3DVertexShader9 *checked_vs = NULL;
        IDirect3DPixelShader9 *checked_ps = NULL;
        EXPECT(device->lpVtbl->CreateVertexShader(device, vs_c255, &checked_vs) == D3D_OK);
        checked_vs->lpVtbl->Release(checked_vs);
        EXPECT(device->lpVtbl->CreateVertexShader(device, vs_c256, &checked_vs) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->CreatePixelShader(device, ps_c223, &checked_ps) == D3D_OK);
        checked_ps->lpVtbl->Release(checked_ps);
        EXPECT(device->lpVtbl->CreatePixelShader(device, ps_c224, &checked_ps) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->CreatePixelShader(device, ps_2_b0, &checked_ps) == D3DERR_INVALIDCALL);
    }
    EXPECT(device->lpVtbl->SetVertexShader(device, vs) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps) == D3D_OK);
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
        D3DDECL_END()};
    IDirect3DVertexDeclaration9 *declaration = NULL;
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, elements, &declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    const float scale[4] = {1, 1, 1, 1}, offset[4] = {0, 0, 0, 0};
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 0, scale, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 1, offset, 1) == D3D_OK);
    const float weights[8] = {0.25f, 0, 0, 0, 0.125f, 0, 0, 0};
    EXPECT(device->lpVtbl->SetPixelShaderConstantF(device, 0, weights, 2) == D3D_OK);
    const int two_from_0[4] = {2, 0, 1, 0}, one_from_1[4] = {1, 1, 1, 0};
    const BOOL off = FALSE, on = TRUE;
    uint32_t pixel = 0;

    // Two loop passes from aL 0: red 0.375 (+0.25 in l0), green 1 (red > 0.5), blue 0.5 + 0.25 (rep, break).
    EXPECT(device->lpVtbl->SetPixelShaderConstantI(device, 0, two_from_0, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShaderConstantB(device, 0, &off, 1) == D3D_OK);
    if (draw(device, 0xffff0000, &pixel)) return 1;
    EXPECT_PIXEL(pixel, 0x9fffbf);
    // b0 flips the sum: (0.625, 1, 1) before the rest; blue clamps.
    EXPECT(device->lpVtbl->SetPixelShaderConstantB(device, 0, &on, 1) == D3D_OK);
    if (draw(device, 0xffff0000, &pixel)) return 1;
    EXPECT_PIXEL(pixel, 0xdfffff);
    // One pass from aL 1 reads c1 alone: red 0.125 + 0.25.
    EXPECT(device->lpVtbl->SetPixelShaderConstantB(device, 0, &off, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShaderConstantI(device, 0, one_from_1, 1) == D3D_OK);
    if (draw(device, 0xffff0000, &pixel)) return 1;
    EXPECT_PIXEL(pixel, 0x60ffbf);
    // Alpha through SRCALPHA, ZERO blending: a red input's predicate holds (alpha 1); a green input's does not
    // (alpha the sum's 0), and if_gt leaves green 0.
    EXPECT(device->lpVtbl->SetPixelShaderConstantI(device, 0, two_from_0, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_ZERO) == D3D_OK);
    if (draw(device, 0xffff0000, &pixel)) return 1;
    EXPECT_PIXEL(pixel, 0x9fffbf);
    if (draw(device, 0xff00ff00, &pixel)) return 1;
    EXPECT_PIXEL(pixel, 0x000000);

    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, FALSE) == D3D_OK);

    // Arithmetic vkd3d-compiler expands (tests/d3d9/asm9.py's math programs), on c0 and c1 with r0 starting as c2.
    struct { const char *name; float c[3][4]; uint32_t expected; } math[] = {
        {"lit", {{0.5f, 0.5f, 0, 2}, {0}, {0, 0, 0, 1}}, 0xff8040},           // (1, 0.5, 0.5^2, 1)
        {"dst", {{0, 0.5f, 0.25f, 0}, {0, 0.5f, 0, 1}, {0}}, 0xff4040},       // (1, 0.5 * 0.5, 0.25, 1)
        {"crs", {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 0, 1}}, 0x0000ff},        // x cross y = z
        {"sgn", {{-0.5f, 0, 2, 1}, {0}, {0}}, 0x0080ff},                     // (-1, 0, 1) * 0.5 + 0.5
        {"sincos", {{0, 0, 0, 0}, {0}, {0, 0, 0.5f, 1}}, 0xff0080},          // (cos 0, sin 0) and r0's 0.5 blue
    };
    for (unsigned m = 0; m < sizeof math / sizeof math[0]; m++) {
        snprintf(path, sizeof path, "%s/%s.ps.d3dbc", directory, math[m].name);
        DWORD *code = load(path);
        EXPECT(code != NULL);
        IDirect3DPixelShader9 *shader = NULL;
        EXPECT(device->lpVtbl->CreatePixelShader(device, code, &shader) == D3D_OK);
        EXPECT(device->lpVtbl->SetPixelShader(device, shader) == D3D_OK);
        EXPECT(device->lpVtbl->SetPixelShaderConstantF(device, 0, &math[m].c[0][0], 3) == D3D_OK);
        if (draw(device, 0xffffffff, &pixel)) return 1;
        if (!near(pixel, math[m].expected, __LINE__)) { fprintf(stderr, "%s\n", math[m].name); return 1; }
        EXPECT(device->lpVtbl->SetPixelShader(device, NULL) == D3D_OK);
        shader->lpVtbl->Release(shader);
        free(code);
    }

    declaration->lpVtbl->Release(declaration);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);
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
    if (run(d3d, window, directory)) return 1;
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 flow control: ok\n");
    return 0;
}
