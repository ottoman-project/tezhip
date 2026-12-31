// Tezhip's Direct3D 9 fixed-function lighting: directional, point and spot lights (attenuation,
// range, spot cone), specular with SPECULARENABLE (added by the pixel stage), global and per-light ambient, emissive,
// the material colour sources and COLORVERTEX, NORMALIZENORMALS, and lights in world space under a View transform.
// A small quad around the centre, symmetric about the view axis, lights each corner alike, so the centre pixel holds
// the corner's value, which the test computes from Direct3D 9's formulas.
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
#define E 0.2f   // the quad's half extent
#define Z 1.0f   // its depth

static uint32_t centre;

static int read_centre(IDirect3DDevice9 *device) {
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    centre = ((const uint32_t *)((const uint8_t *)locked.pBits + 8 * locked.Pitch))[8] & 0xffffff;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    return 0;
}

// Whether the centre is (r, g, b) in [0, 1], within 2 a channel.
static int is(float r, float g, float b) {
    const float want[3] = {r, g, b};
    for (int c = 0; c < 3; c++) {
        int got = (int)((centre >> (16 - 8 * c)) & 0xff);
        float clamped = want[c] < 0 ? 0 : want[c] > 1 ? 1 : want[c];
        int expected = (int)lrintf(clamped * 255);
        if (abs(got - expected) > 2) {
            fprintf(stderr, "centre %06x, expected about (%.3f, %.3f, %.3f)\n", centre, r, g, b);
            return 0;
        }
    }
    return 1;
}

struct vertex { float x, y, z; float nx, ny, nz; DWORD diffuse; };

static int draw(IDirect3DDevice9 *device, float nx, float ny, float nz, DWORD diffuse) {
    const struct vertex q[4] = {{-E, -E, Z, nx, ny, nz, diffuse}, {E, -E, Z, nx, ny, nz, diffuse}, {-E, E, Z, nx, ny, nz, diffuse},
        {E, E, Z, nx, ny, nz, diffuse}};
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    return read_centre(device);
}

static D3DLIGHT9 light_of(D3DLIGHTTYPE type) {
    D3DLIGHT9 l;
    memset(&l, 0, sizeof l);
    l.Type = type;
    l.Diffuse.r = l.Diffuse.g = l.Diffuse.b = 1;
    l.Range = 100;
    l.Attenuation0 = 1;
    return l;
}

static D3DMATERIAL9 material_of(float diffuse, float ambient, float specular, float emissive, float power) {
    D3DMATERIAL9 m;
    memset(&m, 0, sizeof m);
    m.Diffuse.r = m.Diffuse.g = m.Diffuse.b = diffuse; m.Diffuse.a = 1;
    m.Ambient.r = m.Ambient.g = m.Ambient.b = ambient;
    m.Specular.r = m.Specular.g = m.Specular.b = specular;
    m.Emissive.r = emissive;
    m.Power = power;
    return m;
}

static int light(IDirect3DDevice9 *device, const D3DLIGHT9 *l) {
    EXPECT(device->lpVtbl->SetLight(device, 0, l) == D3D_OK);
    EXPECT(device->lpVtbl->LightEnable(device, 0, TRUE) == D3D_OK);
    return 0;
}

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
    EXPECT(device->lpVtbl->GetDeviceCaps(device, &caps) == D3D_OK && caps.MaxActiveLights >= 8);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE) == D3D_OK);
    // The material, not the vertex colour, gives the diffuse colour below (but where the sources are tested).
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_MATERIAL) == D3D_OK);
    D3DMATERIAL9 m = material_of(1, 0, 0, 0, 0);
    EXPECT(device->lpVtbl->SetMaterial(device, &m) == D3D_OK);

    // A directional light along +z on a normal facing the eye: full diffuse; at 60 degrees, half.
    D3DLIGHT9 l = light_of(D3DLIGHT_DIRECTIONAL);
    l.Direction.z = 1;
    if (light(device, &l) || draw(device, 0, 0, -1, 0xffffffff)) return 1;
    EXPECT(is(1, 1, 1));
    l.Direction.x = sinf((float)M_PI / 3); l.Direction.z = cosf((float)M_PI / 3);
    if (light(device, &l) || draw(device, 0, 0, -1, 0xffffffff)) return 1;
    EXPECT(is(0.5f, 0.5f, 0.5f));
    // An unnormalized normal (0, 0, -0.5) halves it; NORMALIZENORMALS makes it whole.
    l.Direction.x = 0; l.Direction.z = 1;
    if (light(device, &l) || draw(device, 0, 0, -0.5f, 0xffffffff)) return 1;
    EXPECT(is(0.5f, 0.5f, 0.5f));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_NORMALIZENORMALS, TRUE) == D3D_OK);
    if (draw(device, 0, 0, -0.5f, 0xffffffff)) return 1;
    EXPECT(is(1, 1, 1));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_NORMALIZENORMALS, FALSE) == D3D_OK);

    // A point light at the eye (behind it, at z -1), attenuated by d^2: each corner at (E, E, Z).
    const float dx = E, dy = E, dz = Z + 1;
    const float d2 = dx * dx + dy * dy + dz * dz, d = sqrtf(d2);
    const float n_dot_l = dz / d;
    l = light_of(D3DLIGHT_POINT);
    l.Position.z = -1;
    l.Attenuation0 = 0; l.Attenuation2 = 1;
    if (light(device, &l) || draw(device, 0, 0, -1, 0xffffffff)) return 1;
    EXPECT(is(n_dot_l / d2, n_dot_l / d2, n_dot_l / d2));
    // Past its range it lights nothing.
    l.Range = d - 0.01f;
    if (light(device, &l) || draw(device, 0, 0, -1, 0xffffffff)) return 1;
    EXPECT(is(0, 0, 0));
    // A spot light there along +z: inside its inner cone whole; between the cones partly; outside nothing.
    l = light_of(D3DLIGHT_SPOT);
    l.Position.z = -1;
    l.Direction.z = 1;
    l.Falloff = 1;
    const float rho = dz / d;   // the corner's angle from the axis, as a cosine
    l.Theta = 2 * acosf(rho) + 0.2f; l.Phi = l.Theta + 0.4f;
    if (light(device, &l) || draw(device, 0, 0, -1, 0xffffffff)) return 1;
    EXPECT(is(n_dot_l, n_dot_l, n_dot_l));
    l.Theta = 2 * acosf(rho) - 0.2f; l.Phi = 2 * acosf(rho) + 0.2f;
    {
        float inner = cosf(l.Theta / 2), outer = cosf(l.Phi / 2), spot = (rho - outer) / (inner - outer);
        if (light(device, &l) || draw(device, 0, 0, -1, 0xffffffff)) return 1;
        EXPECT(is(n_dot_l * spot, n_dot_l * spot, n_dot_l * spot));
    }
    l.Theta = 2 * acosf(rho) - 0.4f; l.Phi = 2 * acosf(rho) - 0.2f;
    if (light(device, &l) || draw(device, 0, 0, -1, 0xffffffff)) return 1;
    EXPECT(is(0, 0, 0));

    // Specular (Power 0: 1 where lit) with SPECULARENABLE, the pixel stage adding it; none without.
    l = light_of(D3DLIGHT_DIRECTIONAL);
    l.Direction.z = 1;
    l.Diffuse.r = l.Diffuse.g = l.Diffuse.b = 0;
    l.Specular.r = l.Specular.g = l.Specular.b = 1;
    m = material_of(0, 0, 1, 0, 0);
    EXPECT(device->lpVtbl->SetMaterial(device, &m) == D3D_OK);
    if (light(device, &l) || draw(device, 0, 0, -1, 0xffffffff)) return 1;
    EXPECT(is(0, 0, 0));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SPECULARENABLE, TRUE) == D3D_OK);
    if (draw(device, 0, 0, -1, 0xffffffff)) return 1;
    EXPECT(is(1, 1, 1));
    // Power 30 with a local viewer at the corner: (N.H)^30, H between L (0, 0, -1) and V toward the eye.
    {
        m = material_of(0, 0, 1, 0, 30);
        EXPECT(device->lpVtbl->SetMaterial(device, &m) == D3D_OK);
        float v[3] = {-E, -E, -Z}, length = sqrtf(E * E + E * E + Z * Z);
        float h[3] = {v[0] / length, v[1] / length, v[2] / length - 1};
        float hl = sqrtf(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]);
        float s = powf(-h[2] / hl, 30);
        if (draw(device, 0, 0, -1, 0xffffffff)) return 1;
        EXPECT(is(s, s, s));
    }
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SPECULARENABLE, FALSE) == D3D_OK);

    // Ambient: AMBIENT (0.25 grey) times the material's ambient, plus the light's ambient; emissive red adds.
    l = light_of(D3DLIGHT_DIRECTIONAL);
    l.Direction.z = 1;
    l.Diffuse.r = l.Diffuse.g = l.Diffuse.b = 0;
    l.Ambient.g = 0.5f;
    m = material_of(0, 1, 0, 0.25f, 0);
    EXPECT(device->lpVtbl->SetMaterial(device, &m) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_AMBIENT, 0xff404040) == D3D_OK);
    if (light(device, &l) || draw(device, 0, 0, -1, 0xffffffff)) return 1;
    EXPECT(is(0.25f + 0.25f, 0.25f + 0.5f, 0.25f));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_AMBIENT, 0) == D3D_OK);

    // The diffuse colour's source: the vertex's (COLOR1) with COLORVERTEX, else the material's.
    l = light_of(D3DLIGHT_DIRECTIONAL);
    l.Direction.z = 1;
    m = material_of(0, 0, 0, 0, 0);
    m.Diffuse.b = 1;
    EXPECT(device->lpVtbl->SetMaterial(device, &m) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1) == D3D_OK);
    if (light(device, &l) || draw(device, 0, 0, -1, 0xffff0000)) return 1;
    EXPECT(is(1, 0, 0));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_COLORVERTEX, FALSE) == D3D_OK);
    if (draw(device, 0, 0, -1, 0xffff0000)) return 1;
    EXPECT(is(0, 0, 1));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_COLORVERTEX, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_MATERIAL) == D3D_OK);
    if (draw(device, 0, 0, -1, 0xffff0000)) return 1;
    EXPECT(is(0, 0, 1));

    // The ambient and emissive colours' sources (no lights, AMBIENT white): COLOR1 (the vertex's red) and COLOR2 (no
    // specular colour in this format: the material's, here emissive blue 0.25) for ambient and emissive.
    EXPECT(device->lpVtbl->LightEnable(device, 0, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_AMBIENT, 0xffffffff) == D3D_OK);
    m = material_of(0, 0, 0, 0, 0);
    m.Ambient.b = 0.5f; m.Emissive.b = 0.25f;
    EXPECT(device->lpVtbl->SetMaterial(device, &m) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_COLOR1) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_COLOR2) == D3D_OK);
    if (draw(device, 0, 0, -1, 0xffff0000)) return 1;
    EXPECT(is(1, 0, 0.25f));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_COLOR1) == D3D_OK);
    if (draw(device, 0, 0, -1, 0xffff0000)) return 1;
    EXPECT(is(1, 0, 0.5f));
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_EMISSIVEMATERIALSOURCE, D3DMCS_MATERIAL) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_AMBIENT, 0) == D3D_OK);

    // Lights are in world space: View turns the camera 90 degrees about y, so a light along world +x lights a
    // surface facing the camera, whose normal (World identity) is world -x.
    l = light_of(D3DLIGHT_DIRECTIONAL);
    l.Direction.x = 1;
    m = material_of(1, 0, 0, 0, 0);
    EXPECT(device->lpVtbl->SetMaterial(device, &m) == D3D_OK);
    D3DMATRIX view;
    memset(&view, 0, sizeof view);
    // Rows: world x maps to camera z, world z to camera -x (a left-handed turn of 90 degrees about y).
    view._13 = 1; view._22 = 1; view._31 = -1; view._44 = 1;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_VIEW, &view) == D3D_OK);
    {
        // Positions in world space whose camera-space image is the usual small quad at depth Z: world (Z, y, -x).
        const struct vertex q[4] = {{Z, -E, E, -1, 0, 0, 0xffffffff}, {Z, -E, -E, -1, 0, 0, 0xffffffff}, {Z, E, E, -1, 0, 0, 0xffffffff},
            {Z, E, -E, -1, 0, 0, 0xffffffff}};
        if (light(device, &l)) return 1;
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
        EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        if (read_centre(device)) return 1;
        EXPECT(is(1, 1, 1));
        // A world matrix set alone between two draws of a pass reaches its rows (World x View x Projection and the
        // normal matrix): View back to identity, a first draw moved off the target, then World the same turn, so the
        // quad's positions and normal (now in object space) land at the centre facing the camera, lit by a light along
        // +z. With World x View x Projection stale the quad would miss the centre; with the normal matrix stale, N.L
        // would be 0. (A Clear starts a pass, which writes every row again; the second draw does not follow one.)
        D3DMATRIX identity;
        memset(&identity, 0, sizeof identity);
        identity._11 = identity._22 = identity._33 = identity._44 = 1;
        EXPECT(device->lpVtbl->SetTransform(device, D3DTS_VIEW, &identity) == D3D_OK);
        l = light_of(D3DLIGHT_DIRECTIONAL);
        l.Direction.z = 1;
        if (light(device, &l) || draw(device, 0, 0, -1, 0xffffffff)) return 1;
        EXPECT(is(1, 1, 1));
        D3DMATRIX away = identity;
        away._41 = 5;
        EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLD, &away) == D3D_OK);
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
        EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLD, &view) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        if (read_centre(device)) return 1;
        EXPECT(is(1, 1, 1));
        EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLD, &identity) == D3D_OK);
    }

    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 lighting: ok\n");
    return 0;
}
