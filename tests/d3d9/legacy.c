// Tezhip's Direct3D 9 pixel shaders 1.x: tests/d3d9/asm9.py's ps_1_1 and ps_1_4 programs drawn
// through fixed-function vertex processing (pre-transformed positions, two texture coordinate sets): tex, texcoord,
// cnd on r0's alpha with clamped constants, texbem with BUMPENVMAT00, texkill on texture coordinates, ps_1_4's
// texld and texcrd, and a cube texture read by tex through the variant for the bound texture's kind.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 8

static const char *directory = "tests/d3d9";

static IDirect3DPixelShader9 *shader(IDirect3DDevice9 *device, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/ps1_%s.ps.d3dbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    size_t size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    DWORD *code = malloc(size);
    IDirect3DPixelShader9 *made = NULL;
    if (fread(code, 1, size, f) == size && device->lpVtbl->CreatePixelShader(device, code, &made) != D3D_OK) made = NULL;
    fclose(f);
    free(code);
    return made;
}

struct vertex { float x, y, z, rhw, u0, v0, w0, u1, v1; };
#define FVF (D3DFVF_XYZRHW | D3DFVF_TEX2 | D3DFVF_TEXCOORDSIZE3(0) | D3DFVF_TEXCOORDSIZE2(1))

// A quad over the target: texture coordinates 0 run from (a0, b0) at the top left to (a1, b1) at the bottom right
// with `w0`; coordinates 1 from 0 to 1.
static int draw(IDirect3DDevice9 *device, float a0, float b0, float a1, float b1, float w0) {
    const float l = -0.5f, r = SIZE - 0.5f;
    const struct vertex quad[4] = {{l, l, 0.5f, 1, a0, b0, w0, 0, 0}, {r, l, 0.5f, 1, a1, b0, w0, 1, 0}, {l, r, 0.5f, 1, a0, b1, w0, 0, 1},
        {r, r, 0.5f, 1, a1, b1, w0, 1, 1}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return 0;
}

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
        if (a - b > 2 || b - a > 2) return 0;
    }
    return 1;
}

static int pixel_is(const uint32_t *pixels, int x, int y, uint32_t want, int line) {
    if (near(pixels[y * SIZE + x], want)) return 0;
    fprintf(stderr, "line %d: pixel (%d, %d) is %06x, expected %06x\n", line, x, y, pixels[y * SIZE + x], want);
    return 1;
}
#define EXPECT_PIXEL(x, y, want) EXPECT(pixel_is(pixels, x, y, want, __LINE__) == 0)

static IDirect3DTexture9 *texture(IDirect3DDevice9 *device, UINT side, const uint32_t *texels) {
    IDirect3DTexture9 *made = NULL;
    if (device->lpVtbl->CreateTexture(device, side, side, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &made, NULL) != D3D_OK) return NULL;
    D3DLOCKED_RECT locked;
    made->lpVtbl->LockRect(made, 0, &locked, NULL, 0);
    for (UINT y = 0; y < side; y++) memcpy((uint8_t *)locked.pBits + y * locked.Pitch, texels + y * side, side * 4);
    made->lpVtbl->UnlockRect(made, 0);
    return made;
}

static DWORD float_bits(float value) { DWORD bits; memcpy(&bits, &value, 4); return bits; }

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
    EXPECT(device->lpVtbl->SetFVF(device, FVF) == D3D_OK);
    uint32_t pixels[SIZE * SIZE];
    const uint32_t quadrants[4] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffffff};
    IDirect3DTexture9 *tiles = texture(device, 2, quadrants);
    EXPECT(tiles != NULL);

    // tex: stage 0's texture, its quadrants at Direct3D 9's centres.
    IDirect3DPixelShader9 *tex = shader(device, "tex");
    EXPECT(tex != NULL);
    EXPECT(device->lpVtbl->SetPixelShader(device, tex) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)tiles) == D3D_OK);
    if (draw(device, 0, 0, 1, 1, 0) || read_back(device, pixels)) return 1;
    EXPECT_PIXEL(1, 1, 0xff0000);
    EXPECT_PIXEL(6, 1, 0x00ff00);
    EXPECT_PIXEL(1, 6, 0x0000ff);
    EXPECT_PIXEL(6, 6, 0xffffff);

    // texcoord: the coordinates as a colour.
    IDirect3DPixelShader9 *texcoord = shader(device, "texcoord");
    EXPECT(texcoord != NULL && device->lpVtbl->SetPixelShader(device, texcoord) == D3D_OK);
    if (draw(device, 0.25f, 0.5f, 0.25f, 0.5f, 0.75f) || read_back(device, pixels)) return 1;
    EXPECT_PIXEL(3, 3, 0x4080bf);

    // ps_1_x clamps constants to [-1, 1]: c3 = 2 times 0.5 is 0.5.
    IDirect3DPixelShader9 *clamp = shader(device, "clamp");
    EXPECT(clamp != NULL && device->lpVtbl->SetPixelShader(device, clamp) == D3D_OK);
    const float twos[4] = {2, 2, 2, 2};
    EXPECT(device->lpVtbl->SetPixelShaderConstantF(device, 3, twos, 1) == D3D_OK);
    if (draw(device, 0, 0, 1, 1, 0) || read_back(device, pixels)) return 1;
    EXPECT_PIXEL(2, 2, 0x808080);
    clamp->lpVtbl->Release(clamp);
    // def's constants clamp too: 2 (as 1) plus -0.75 is 0.25.
    IDirect3DPixelShader9 *clamp_def = shader(device, "clamp_def");
    EXPECT(clamp_def != NULL && device->lpVtbl->SetPixelShader(device, clamp_def) == D3D_OK);
    if (draw(device, 0, 0, 1, 1, 0) || read_back(device, pixels)) return 1;
    EXPECT_PIXEL(2, 2, 0x404040);

    // ps_1_4's texdepth writes r5.r / r5.g, clamped, and 1 for a zero green: shown by clamp_def's quad at z 0.5 drawn
    // after it with ZFUNC LESS (passing where the written depth is above 0.5).
    {
        IDirect3DSurface9 *depth = NULL;
        EXPECT(device->lpVtbl->CreateDepthStencilSurface(device, SIZE, SIZE, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &depth, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->SetDepthStencilSurface(device, depth) == D3D_OK);
        IDirect3DPixelShader9 *texdepth = shader(device, "texdepth");
        EXPECT(texdepth != NULL);
        const float ratios[3][4] = {{0.5f, 0, 0, 0}, {0.25f, 1, 0, 0}, {1, 0.5f, 0, 0}};
        const uint32_t shown[3] = {0x404040, 0x000000, 0x404040};
        for (int c = 0; c < 3; c++) {
            EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_TRUE) == D3D_OK);
            EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZWRITEENABLE, TRUE) == D3D_OK);
            EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_ALWAYS) == D3D_OK);
            EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_ZBUFFER, 0, 0, 0) == D3D_OK);
            EXPECT(device->lpVtbl->SetPixelShader(device, texdepth) == D3D_OK);
            EXPECT(device->lpVtbl->SetPixelShaderConstantF(device, 0, ratios[c], 1) == D3D_OK);
            if (draw(device, 0, 0, 1, 1, 0)) return 1;
            EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZWRITEENABLE, FALSE) == D3D_OK);
            EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_LESS) == D3D_OK);
            EXPECT(device->lpVtbl->SetPixelShader(device, clamp_def) == D3D_OK);
            if (draw(device, 0, 0, 1, 1, 0) || read_back(device, pixels)) return 1;
            EXPECT_PIXEL(2, 2, shown[c]);
        }
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
        EXPECT(device->lpVtbl->SetDepthStencilSurface(device, NULL) == D3D_OK);
        texdepth->lpVtbl->Release(texdepth);
        depth->lpVtbl->Release(depth);
    }
    clamp_def->lpVtbl->Release(clamp_def);

    // cnd on r0's alpha (c3's): red above 0.5, green below (and at 2, clamped).
    IDirect3DPixelShader9 *cnd = shader(device, "cnd");
    EXPECT(cnd != NULL && device->lpVtbl->SetPixelShader(device, cnd) == D3D_OK);
    const float alphas[3][4] = {{0, 0, 0, 0.75f}, {0, 0, 0, 0.25f}, {0, 0, 0, 2}};
    const uint32_t picked[3] = {0xff0000, 0x00ff00, 0xff0000};
    for (int a = 0; a < 3; a++) {
        EXPECT(device->lpVtbl->SetPixelShaderConstantF(device, 3, alphas[a], 1) == D3D_OK);
        if (draw(device, 0, 0, 1, 1, 0) || read_back(device, pixels)) return 1;
        EXPECT_PIXEL(2, 2, picked[a]);
    }

    // texbem: stage 0 (red 1) times BUMPENVMAT00 0.5 moves stage 1's coordinates half a texture right.
    const uint32_t red = 0xffff0000;
    IDirect3DTexture9 *bump = texture(device, 1, &red);
    IDirect3DPixelShader9 *texbem = shader(device, "texbem");
    EXPECT(bump != NULL && texbem != NULL && device->lpVtbl->SetPixelShader(device, texbem) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)bump) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 1, (IDirect3DBaseTexture9 *)tiles) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 1, D3DTSS_BUMPENVMAT00, float_bits(0.5f)) == D3D_OK);
    if (draw(device, 0, 0, 1, 1, 0) || read_back(device, pixels)) return 1;
    EXPECT_PIXEL(1, 1, 0x00ff00);
    EXPECT_PIXEL(6, 1, 0xff0000);
    EXPECT_PIXEL(1, 6, 0xffffff);
    // Without the matrix, no move.
    EXPECT(device->lpVtbl->SetTextureStageState(device, 1, D3DTSS_BUMPENVMAT00, 0) == D3D_OK);
    if (draw(device, 0, 0, 1, 1, 0) || read_back(device, pixels)) return 1;
    EXPECT_PIXEL(1, 1, 0xff0000);
    EXPECT(device->lpVtbl->SetTexture(device, 1, NULL) == D3D_OK);

    // texkill: coordinates from -1 to 1 across; the left half (negative u) is discarded.
    IDirect3DPixelShader9 *texkill = shader(device, "texkill");
    EXPECT(texkill != NULL && device->lpVtbl->SetPixelShader(device, texkill) == D3D_OK);
    if (draw(device, -1, 0.5f, 1, 0.5f, 0.5f) || read_back(device, pixels)) return 1;
    EXPECT_PIXEL(2, 4, 0x000000);
    EXPECT_PIXEL(5, 4, 0xffffff);

    // ps_1_4: texld r0, t0 times texcrd r1, t1 (coordinates 1, running 0 to 1 across and down, z 0).
    IDirect3DPixelShader9 *texld = shader(device, "texld");
    EXPECT(texld != NULL && device->lpVtbl->SetPixelShader(device, texld) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)tiles) == D3D_OK);
    if (draw(device, 0, 0, 1, 1, 0) || read_back(device, pixels)) return 1;
    // The quad's edges are at -0.5, so pixel x reads coordinates (x + 0.5) / 8. At (6, 1): green times
    // (0.8125, 0.1875, 0): (0, 0.1875, 0); at (6, 6): white times (0.8125, 0.8125, 0).
    EXPECT_PIXEL(6, 1, 0x003000);
    EXPECT_PIXEL(6, 6, 0xcfcf00);

    // A cube texture read by ps_1_1's tex: the variant for a cube at stage 0; -y reads face 3.
    IDirect3DCubeTexture9 *cube = NULL;
    EXPECT(device->lpVtbl->CreateCubeTexture(device, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cube, NULL) == D3D_OK);
    const uint32_t faces[6] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffff00, 0xffff00ff, 0xff00ffff};
    for (UINT face = 0; face < 6; face++) {
        D3DLOCKED_RECT locked;
        EXPECT(cube->lpVtbl->LockRect(cube, (D3DCUBEMAP_FACES)face, 0, &locked, NULL, 0) == D3D_OK);
        *(uint32_t *)locked.pBits = faces[face];
        EXPECT(cube->lpVtbl->UnlockRect(cube, (D3DCUBEMAP_FACES)face, 0) == D3D_OK);
    }
    EXPECT(device->lpVtbl->SetPixelShader(device, tex) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)cube) == D3D_OK);
    if (draw(device, 0.1f, -1, 0.1f, -1, 0.2f) || read_back(device, pixels)) return 1;
    EXPECT_PIXEL(4, 4, 0xffff00);
    // And the 2D texture again: the default variant.
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)tiles) == D3D_OK);
    if (draw(device, 0, 0, 1, 1, 0) || read_back(device, pixels)) return 1;
    EXPECT_PIXEL(6, 6, 0xffffff);

    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, NULL) == D3D_OK);
    IDirect3DPixelShader9 *all[6] = {tex, texcoord, cnd, texbem, texkill, texld};
    for (int s = 0; s < 6; s++) all[s]->lpVtbl->Release(all[s]);
    cube->lpVtbl->Release(cube);
    bump->lpVtbl->Release(bump);
    tiles->lpVtbl->Release(tiles);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 ps_1_x: ok\n");
    return 0;
}
