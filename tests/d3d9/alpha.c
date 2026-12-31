// Tezhip's Direct3D 9 alpha test, multiple render targets and vertex textures: ALPHATESTENABLE
// with each kind of ALPHAFUNC against ALPHAREF, through a fixed-function pixel program and a shader (each drawn by
// its alpha-test variant), a pixel shader writing two render targets at once, and a vs_3_0 shader reading a texture.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 4

static const char *directory = "tests/d3d9";

static DWORD *load(const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", directory, name);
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

// `surface`'s pixel (1, 1) as 0x00RRGGBB.
static int pixel_of(IDirect3DDevice9 *device, IDirect3DSurface9 *surface, uint32_t *pixel) {
    D3DSURFACE_DESC desc;
    EXPECT(surface->lpVtbl->GetDesc(surface, &desc) == D3D_OK);
    IDirect3DSurface9 *copy = NULL;
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, desc.Format, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, surface, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    *pixel = ((const uint32_t *)((const uint8_t *)locked.pBits + locked.Pitch))[1] & 0x00ffffffu;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    return 0;
}

struct tl_vertex { float x, y, z, rhw; DWORD color; };
struct vertex { float x, y, z, w; DWORD color; };

static int draw_tl(IDirect3DDevice9 *device, DWORD color) {
    const float l = -0.5f, r = SIZE - 0.5f;
    const struct tl_vertex q[4] = {{l, l, 0.5f, 1, color}, {r, l, 0.5f, 1, color}, {l, r, 0.5f, 1, color}, {r, r, 0.5f, 1, color}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return 0;
}

static int draw(IDirect3DDevice9 *device, DWORD color) {
    const struct vertex q[4] = {{-1, 1, 0.5f, 1, color}, {1, 1, 0.5f, 1, color}, {-1, -1, 0.5f, 1, color}, {1, -1, 0.5f, 1, color}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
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
    EXPECT(device->lpVtbl->GetDeviceCaps(device, &caps) == D3D_OK && caps.NumSimultaneousRTs == 4);
    IDirect3DSurface9 *back = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    uint32_t pixel = 0;

    // Fixed function: the diffuse alpha (0x80) tested.
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHATESTENABLE, TRUE) == D3D_OK);
    struct { DWORD function, reference; uint32_t expected; } cases[] = {
        {D3DCMP_GREATER, 0x7f, 0x00ff00}, {D3DCMP_GREATER, 0x80, 0x000000}, {D3DCMP_GREATEREQUAL, 0x80, 0x00ff00},
        {D3DCMP_LESS, 0x80, 0x000000}, {D3DCMP_LESS, 0x81, 0x00ff00}, {D3DCMP_EQUAL, 0x80, 0x00ff00}, {D3DCMP_NOTEQUAL, 0x80, 0x000000},
        {D3DCMP_LESSEQUAL, 0x80, 0x00ff00}, {D3DCMP_NEVER, 0, 0x000000}, {D3DCMP_ALWAYS, 0xff, 0x00ff00},
    };
    for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAFUNC, cases[c].function) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAREF, cases[c].reference) == D3D_OK);
        if (draw_tl(device, 0x8000ff00) || pixel_of(device, back, &pixel)) return 1;
        if (pixel != cases[c].expected) {
            fprintf(stderr, "case %u (function %lu, reference %#lx): %06x, expected %06x\n", c, (unsigned long)cases[c].function,
                (unsigned long)cases[c].reference, pixel, cases[c].expected);
            return 1;
        }
    }
    // Within one pass (no Clear between the draws): an ALPHAREF set while no bound stage tests alpha reaches the
    // pipeline that does. 0x10 is pushed by a testing draw (LESS discards the 0x80 red quad), the test turned off (red
    // draws), ALPHAREF set to 0x90 and drawn past, then the test turned on: 0x90 lets the 0x80 green quad over the
    // red one; the stale 0x10 would not.
    {
        const float l = -0.5f, r = SIZE - 0.5f;
        const struct tl_vertex red[4] = {{l, l, 0.5f, 1, 0x80ff0000}, {r, l, 0.5f, 1, 0x80ff0000}, {l, r, 0.5f, 1, 0x80ff0000},
            {r, r, 0.5f, 1, 0x80ff0000}};
        const struct tl_vertex green[4] = {{l, l, 0.5f, 1, 0x8000ff00}, {r, l, 0.5f, 1, 0x8000ff00}, {l, r, 0.5f, 1, 0x8000ff00},
            {r, r, 0.5f, 1, 0x8000ff00}};
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
        EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAFUNC, D3DCMP_LESS) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAREF, 0x10) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHATESTENABLE, TRUE) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, red, sizeof red[0]) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHATESTENABLE, FALSE) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, red, sizeof red[0]) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAREF, 0x90) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, red, sizeof red[0]) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHATESTENABLE, TRUE) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, green, sizeof green[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        if (pixel_of(device, back, &pixel)) return 1;
        EXPECT(pixel == 0x00ff00);
    }
    // With the test off, everything draws.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAFUNC, D3DCMP_NEVER) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHATESTENABLE, FALSE) == D3D_OK);
    if (draw_tl(device, 0x8000ff00) || pixel_of(device, back, &pixel)) return 1;
    EXPECT(pixel == 0x00ff00);

    // A shader: the colour times c0 (alpha 0.25 here), tested LESS against 0x80, then GREATER.
    DWORD *vs_code = load("draws.vs_main.d3dbc"), *ps_code = load("draws.ps_main.d3dbc"), *two_code = load("draws.ps_two.d3dbc");
    EXPECT(vs_code && ps_code && two_code);
    IDirect3DVertexShader9 *vs = NULL;
    IDirect3DPixelShader9 *ps = NULL, *two = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs_code, &vs) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_code, &ps) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, two_code, &two) == D3D_OK);
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
        D3DDECL_END()};
    IDirect3DVertexDeclaration9 *declaration = NULL;
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, elements, &declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, vs) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    const float scale[4] = {1, 1, 1, 1}, offset[4] = {0, 0, 0, 0}, tint[4] = {1, 1, 1, 0.25f};
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 0, scale, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 1, offset, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShaderConstantF(device, 0, tint, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHATESTENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAREF, 0x80) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAFUNC, D3DCMP_LESS) == D3D_OK);
    if (draw(device, 0xffff0000) || pixel_of(device, back, &pixel)) return 1;
    EXPECT(pixel == 0xff0000);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAFUNC, D3DCMP_GREATER) == D3D_OK);
    if (draw(device, 0xffff0000) || pixel_of(device, back, &pixel)) return 1;
    EXPECT(pixel == 0x000000);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHATESTENABLE, FALSE) == D3D_OK);

    // Two render targets: the colour into the back buffer, its complement into a second target.
    IDirect3DSurface9 *second = NULL;
    EXPECT(device->lpVtbl->CreateRenderTarget(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &second, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderTarget(device, 1, second) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderTarget(device, 4, second) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetPixelShader(device, two) == D3D_OK);
    if (draw(device, 0xffff8000)) return 1;
    if (pixel_of(device, back, &pixel)) return 1;
    EXPECT(pixel == 0xff8000);
    if (pixel_of(device, second, &pixel)) return 1;
    EXPECT(pixel == 0x007fff);
    EXPECT(device->lpVtbl->SetRenderTarget(device, 1, NULL) == D3D_OK);

    // A vertex texture: vs_3_0's tex2Dlod at D3DVERTEXTEXTURESAMPLER0 (a 1x1 green texture) as the colour.
    DWORD *fetch_code = load("draws.vs_fetch.d3dbc");
    IDirect3DVertexShader9 *fetch = NULL;
    EXPECT(fetch_code && device->lpVtbl->CreateVertexShader(device, fetch_code, &fetch) == D3D_OK);
    IDirect3DTexture9 *green = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &green, NULL) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(green->lpVtbl->LockRect(green, 0, &locked, NULL, 0) == D3D_OK);
    *(uint32_t *)locked.pBits = 0xff00ff00;
    EXPECT(green->lpVtbl->UnlockRect(green, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, fetch) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps) == D3D_OK);
    const float white[4] = {1, 1, 1, 1};
    EXPECT(device->lpVtbl->SetPixelShaderConstantF(device, 0, white, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, D3DVERTEXTEXTURESAMPLER0, (IDirect3DBaseTexture9 *)green) == D3D_OK);
    if (draw(device, 0xffff0000) || pixel_of(device, back, &pixel)) return 1;
    EXPECT(pixel == 0x00ff00);
    EXPECT(device->lpVtbl->SetTexture(device, D3DVERTEXTEXTURESAMPLER0, NULL) == D3D_OK);
    green->lpVtbl->Release(green);
    fetch->lpVtbl->Release(fetch);
    free(fetch_code);

    second->lpVtbl->Release(second);
    declaration->lpVtbl->Release(declaration);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);
    two->lpVtbl->Release(two);
    back->lpVtbl->Release(back);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    free(vs_code);
    free(ps_code);
    free(two_code);
    printf("d3d9 alpha test and targets: ok\n");
    return 0;
}
