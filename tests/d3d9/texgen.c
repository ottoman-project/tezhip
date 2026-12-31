// Tezhip's Direct3D 9 fixed-function texture coordinates: passed through zero-padded; COUNT2 to
// COUNT4 through the stage's texture matrix (1 in the source's first missing component); PROJECTED copying the last
// component to w; generated camera-space normals, positions, reflections and sphere maps; pre-transformed vertices'
// coordinates left alone; and the fixed-function pixel stage dividing by w when PROJECTED. A ps_2_0 shader writes t0
// to an A32B32G32R32F target, so the coordinates read back exactly.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 16

static float got[4];

static int read_centre(IDirect3DDevice9 *device, IDirect3DSurface9 *rt) {
    IDirect3DSurface9 *copy = NULL;
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_A32B32G32R32F, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, rt, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    memcpy(got, (const float *)((const uint8_t *)locked.pBits + 8 * locked.Pitch) + 4 * 8, sizeof got);
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    return 0;
}

static int near4(float x, float y, float z, float w) {
    const float want[4] = {x, y, z, w};
    for (int c = 0; c < 4; c++) {
        if (fabsf(got[c] - want[c]) > 0.002f) {
            fprintf(stderr, "got {%.4f, %.4f, %.4f, %.4f}, expected {%.4f, %.4f, %.4f, %.4f}\n", got[0], got[1], got[2], got[3], x, y, z, w);
            return 0;
        }
    }
    return 1;
}

struct vertex { float x, y, z; float nx, ny, nz; float t[3]; };

// A quad over the target at depth 0.5, its normal and texture coordinates the same at every corner.
static int draw(IDirect3DDevice9 *device, IDirect3DSurface9 *rt, const float normal[3], const float t[3]) {
    struct vertex q[4] = {{-1, -1, 0.5f, 0, 0, 0, {0}}, {1, -1, 0.5f, 0, 0, 0, {0}}, {-1, 1, 0.5f, 0, 0, 0, {0}}, {1, 1, 0.5f, 0, 0, 0, {0}}};
    for (int k = 0; k < 4; k++) {
        q[k].nx = normal[0]; q[k].ny = normal[1]; q[k].nz = normal[2];
        memcpy(q[k].t, t, sizeof q[k].t);
    }
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return read_centre(device, rt);
}

static int stage(IDirect3DDevice9 *device, DWORD flags, DWORD index) {
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_TEXTURETRANSFORMFLAGS, flags) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_TEXCOORDINDEX, index) == D3D_OK);
    return 0;
}

static const DWORD ps_texcoord[] = {
    0xffff0200,
    0x0200001f, 0x80000000, 0xb00f0000,     // dcl t0
    0x02000001, 0x800f0800, 0xb0e40000,     // mov oC0, t0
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
    IDirect3DSurface9 *rt = NULL;
    EXPECT(device->lpVtbl->CreateRenderTarget(device, SIZE, SIZE, D3DFMT_A32B32G32R32F, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderTarget(device, 0, rt) == D3D_OK);
    IDirect3DPixelShader9 *ps = NULL;
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_texcoord, &ps) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    const float no_normal[3] = {0, 0, 0}, t2[3] = {0.8f, 0.2f, 0}, t3[3] = {0.8f, 0.2f, 0.5f};
    const DWORD fvf2 = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE3(0);

    // Two components passed through: zero-padded, w 0; PROJECTED copies v to w.
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE2(0)) == D3D_OK);
    if (stage(device, D3DTTFF_DISABLE, 0) || draw(device, rt, no_normal, t2)) return 1;
    EXPECT(near4(0.8f, 0.2f, 0, 0));
    if (stage(device, D3DTTFF_DISABLE | D3DTTFF_PROJECTED, 0) || draw(device, rt, no_normal, t2)) return 1;
    EXPECT(near4(0.8f, 0.2f, 0, 0.2f));
    // COUNT2: (u, v, 1, 0) through x2 scales and a (0.25, 0.5) third row: (1.85, 0.9), the rest 0.
    D3DMATRIX m;
    memset(&m, 0, sizeof m);
    m._11 = 2; m._22 = 2; m._31 = 0.25f; m._32 = 0.5f; m._44 = 1;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_TEXTURE0, &m) == D3D_OK);
    if (stage(device, D3DTTFF_COUNT2, 0) || draw(device, rt, no_normal, t2)) return 1;
    EXPECT(near4(1.85f, 0.9f, 0, 0));
    // Lit with two lights, the stage's matrix sits after the material's and the lights' rows (fixed.yugo's
    // fixed_layout): the same coordinates; and again after a world matrix set alone (world_rows).
    {
        D3DLIGHT9 light;
        memset(&light, 0, sizeof light);
        light.Type = D3DLIGHT_DIRECTIONAL;
        light.Diffuse.r = 1;
        light.Direction.z = 1;
        for (DWORD k = 0; k < 2; k++) {
            EXPECT(device->lpVtbl->SetLight(device, k, &light) == D3D_OK);
            EXPECT(device->lpVtbl->LightEnable(device, k, TRUE) == D3D_OK);
        }
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, TRUE) == D3D_OK);
        if (draw(device, rt, no_normal, t2)) return 1;
        EXPECT(near4(1.85f, 0.9f, 0, 0));
        D3DMATRIX world;
        memset(&world, 0, sizeof world);
        world._11 = world._22 = world._33 = world._44 = 1;
        world._43 = 0.1f;
        EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLD, &world) == D3D_OK);
        if (draw(device, rt, no_normal, t2)) return 1;
        EXPECT(near4(1.85f, 0.9f, 0, 0));
        world._43 = 0;
        EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLD, &world) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
        for (DWORD k = 0; k < 2; k++) EXPECT(device->lpVtbl->LightEnable(device, k, FALSE) == D3D_OK);
    }
    // COUNT1 passes through as DISABLE does.
    if (stage(device, D3DTTFF_COUNT1, 0) || draw(device, rt, no_normal, t2)) return 1;
    EXPECT(near4(0.8f, 0.2f, 0, 0));
    // COUNT3 | PROJECTED of three components through the identity: (u, v, r), w the third.
    D3DMATRIX identity;
    memset(&identity, 0, sizeof identity);
    identity._11 = identity._22 = identity._33 = identity._44 = 1;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_TEXTURE0, &identity) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, fvf2) == D3D_OK);
    if (stage(device, D3DTTFF_COUNT3 | D3DTTFF_PROJECTED, 0) || draw(device, rt, no_normal, t3)) return 1;
    EXPECT(near4(0.8f, 0.2f, 0.5f, 0.5f));

    // Generated: the camera-space normal (unnormalized without NORMALIZENORMALS), and the position (World moves the
    // quad 0.25 away: z 0.75).
    const float normal[3] = {0.1f, 0.3f, 0.6f};
    if (stage(device, D3DTTFF_DISABLE, D3DTSS_TCI_CAMERASPACENORMAL) || draw(device, rt, normal, t3)) return 1;
    EXPECT(near4(0.1f, 0.3f, 0.6f, 0));
    D3DMATRIX world = identity;
    world._43 = 0.25f;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLD, &world) == D3D_OK);
    if (stage(device, D3DTTFF_DISABLE, D3DTSS_TCI_CAMERASPACEPOSITION) || draw(device, rt, normal, t3)) return 1;
    EXPECT(fabsf(got[2] - 0.75f) < 0.002f && got[3] == 0);
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLD, &identity) == D3D_OK);
    // The reflection of a distant viewer's (0, 0, 1) about the normal (0.6, 0, 0.8): (-0.96, 0, -0.28); its sphere
    // map: m = 2 |(-0.96, 0, -1.28)| = 3.2, so (0.2, 0.5).
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LOCALVIEWER, FALSE) == D3D_OK);
    const float slanted[3] = {0.6f, 0, 0.8f};
    if (stage(device, D3DTTFF_DISABLE, D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR) || draw(device, rt, slanted, t3)) return 1;
    EXPECT(near4(-0.96f, 0, -0.28f, 0));
    if (stage(device, D3DTTFF_DISABLE, D3DTSS_TCI_SPHEREMAP) || draw(device, rt, slanted, t3)) return 1;
    EXPECT(near4(0.2f, 0.5f, 0, 0));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LOCALVIEWER, TRUE) == D3D_OK);

    // Pre-transformed vertices' coordinates are left alone (the usual (u, v, 0, 1)), whatever the flags.
    if (stage(device, D3DTTFF_COUNT2, 0)) return 1;
    {
        const struct { float x, y, z, rhw; float u, v; } q[4] = {{-0.5f, -0.5f, 0.5f, 1, 0.8f, 0.2f}, {SIZE - 0.5f, -0.5f, 0.5f, 1, 0.8f, 0.2f},
            {-0.5f, SIZE - 0.5f, 0.5f, 1, 0.8f, 0.2f}, {SIZE - 0.5f, SIZE - 0.5f, 0.5f, 1, 0.8f, 0.2f}};
        EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_TEX1) == D3D_OK);
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
        EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        if (read_centre(device, rt)) return 1;
        EXPECT(near4(0.8f, 0.2f, 0, 1));
    }

    // The fixed-function pixel stage divides by w when PROJECTED: (0.375, 0.125, 0.5) reads texel (3, 1) of a 4x4
    // texture whose texels hold (x / 4, y / 4); without PROJECTED it reads texel (1, 0).
    EXPECT(device->lpVtbl->SetPixelShader(device, NULL) == D3D_OK);
    IDirect3DTexture9 *texture = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 1, 0, D3DFMT_A32B32G32R32F, D3DPOOL_MANAGED, &texture, NULL) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(texture->lpVtbl->LockRect(texture, 0, &locked, NULL, 0) == D3D_OK);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            float *texel = (float *)((uint8_t *)locked.pBits + y * locked.Pitch) + 4 * x;
            texel[0] = x / 4.0f; texel[1] = y / 4.0f; texel[2] = 0; texel[3] = 1;
        }
    EXPECT(texture->lpVtbl->UnlockRect(texture, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)texture) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, fvf2) == D3D_OK);
    const float projective[3] = {0.375f, 0.125f, 0.5f};
    if (stage(device, D3DTTFF_COUNT3 | D3DTTFF_PROJECTED, 0) || draw(device, rt, no_normal, projective)) return 1;
    EXPECT(near4(0.75f, 0.25f, 0, 1));
    if (stage(device, D3DTTFF_DISABLE, 0) || draw(device, rt, no_normal, projective)) return 1;
    EXPECT(near4(0.25f, 0, 0, 1));
    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    texture->lpVtbl->Release(texture);

    ps->lpVtbl->Release(ps);
    rt->lpVtbl->Release(rt);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 texture coordinates: ok\n");
    return 0;
}
