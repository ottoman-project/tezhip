// Direct3D 9Ex's shared resources, on Metal, between two 9Ex devices and with D3D11:
// - order: a writer renders a shared texture with a slow pixel stage and only submits; the reader, through the texture
//   it opened, reads it back at once (far corner, which the draws write last). Rounds alternate colours, so a read
//   that ran before the writer's draws finished gets the colour before. 9Ex to 9Ex both ways through a texture and a
//   render target surface, then D3D11 to 9Ex and 9Ex to D3D11 through one texture of each's making;
// - opening: a handle opens only a matching description (size, format, levels, kind); D3D11 sees a 9Ex texture with
//   its DXGI format (A8R8G8B8 as B8G8R8A8_UNORM, X8R8G8B8 as B8G8R8X8_UNORM) and refuses a format without one; 9Ex
//   refuses a D3D11 texture with a keyed mutex; volume, DYNAMIC and depth-stencil resources are not shared;
// - lifetime: a texture opened outlives its creator and the creator's device; then the handle opens nothing.
// On host Vulkan sharing is refused (D3DERR_INVALIDCALL) and the caps do not offer it.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"
#include "tezhip/d3d11.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIDE 256
#define MISC_SHARED 0x2u
#define MISC_SHARED_KEYEDMUTEX 0x100u

static const float colours[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 0, 1}};
// The slow stages' loop counts: Direct3D 9's outer count of 255 inner iterations, D3D11's spins (sharing.hlsl).
static const int outer = 16;
static const unsigned spins = 4000;
static const char *directory = "tests/d3d11";

// A colour as an A8R8G8B8 (or B8G8R8A8_UNORM) texel.
static unsigned argb(const float colour[4]) {
    unsigned v = 0;
    const int order[4] = {2, 1, 0, 3};
    for (int k = 0; k < 4; ++k) v |= (unsigned)(colour[order[k]] * 255.0f + 0.5f) << (8 * k);
    return v;
}

static DWORD bits(float f) { DWORD d; memcpy(&d, &f, 4); return d; }

// A 9Ex device with what it draws and reads with.
struct side9 {
    void *layer;
    IDirect3D9Ex *d3d;
    IDirect3DDevice9Ex *d;
    IDirect3DVertexShader9 *vs;
    IDirect3DPixelShader9 *ps;
    IDirect3DQuery9 *event;
    IDirect3DSurface9 *sysmem;
};

static int make_side9(struct side9 *s) {
    memset(s, 0, sizeof *s);
    s->layer = layer_metal(SIDE, SIDE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(s->layer, &window) == S_OK);
    EXPECT(Direct3DCreate9Ex(D3D_SDK_VERSION, &s->d3d) == S_OK);
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = SIDE;
    parameters.BackBufferHeight = SIDE;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    EXPECT(s->d3d->lpVtbl->CreateDeviceEx(s->d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, NULL, &s->d) == D3D_OK);
    // vs_3_0: dcl_position v0; dcl_position o0; mov o0, v0.
    const DWORD vs[] = {0xfffe0300, 0x0200001f, 0x80000000, 0x900f0000, 0x0200001f, 0x80000000, 0xe00f0000, 0x02000001, 0xe00f0000, 0x90e40000,
        0x0000ffff};
    // ps_3_0: defi i0, 255, 0, 1, 0; def c1, 1.0001, 0.3, 0.001, 0; mov r0, c1.z; rep i1 { rep i0 { mad r0, r0, c1.x, c1.y;
    // frc r0, r0 } }; texkill r0 (never: it keeps the loop); mov oC0, c0.
    const DWORD ps[] = {0xffff0300, 0x05000030, 0xf00f0000, 255, 0, 1, 0, 0x05000051, 0xa00f0001, bits(1.0001f), bits(0.3f), bits(0.001f), 0,
        0x02000001, 0x800f0000, 0xa0aa0001, 0x01000026, 0xf0e40001, 0x01000026, 0xf0e40000, 0x04000004, 0x800f0000, 0x80e40000, 0xa0000001,
        0xa0550001, 0x02000013, 0x800f0000, 0x80e40000, 0x00000027, 0x00000027, 0x01000041, 0x800f0000, 0x02000001, 0x800f0800, 0xa0e40000,
        0x0000ffff};
    EXPECT(s->d->lpVtbl->CreateVertexShader(s->d, vs, &s->vs) == D3D_OK);
    EXPECT(s->d->lpVtbl->CreatePixelShader(s->d, ps, &s->ps) == D3D_OK);
    EXPECT(s->d->lpVtbl->CreateQuery(s->d, D3DQUERYTYPE_EVENT, &s->event) == D3D_OK);
    EXPECT(s->d->lpVtbl->CreateOffscreenPlainSurface(s->d, SIDE, SIDE, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &s->sysmem, NULL) == D3D_OK);
    return 0;
}

// Binds the back buffer again, so the device holds no shared surface (a bound render target lives on).
static int unbind9(struct side9 *s) {
    IDirect3DSurface9 *back = NULL;
    EXPECT(s->d->lpVtbl->GetBackBuffer(s->d, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(s->d->lpVtbl->SetRenderTarget(s->d, 0, back) == D3D_OK);
    back->lpVtbl->Release(back);
    return 0;
}

static int drop_side9(struct side9 *s) {
    s->sysmem->lpVtbl->Release(s->sysmem);
    s->event->lpVtbl->Release(s->event);
    s->d->lpVtbl->SetVertexShader(s->d, NULL);
    s->d->lpVtbl->SetPixelShader(s->d, NULL);
    s->ps->lpVtbl->Release(s->ps);
    s->vs->lpVtbl->Release(s->vs);
    if (unbind9(s)) return 1;
    EXPECT(s->d->lpVtbl->Release(s->d) == 0);
    s->d3d->lpVtbl->Release(s->d3d);
    layer_release(s->layer);
    return 0;
}

// Draws `colour` over `target` with the slow stage, several times, and submits the work without waiting (an event
// query's flush, as programs submit on Direct3D 9).
static int draw9(struct side9 *s, IDirect3DSurface9 *target, const float colour[4]) {
    IDirect3DDevice9Ex *d = s->d;
    const float triangle[3][3] = {{-1, -1, 0}, {-1, 3, 0}, {3, -1, 0}};
    const int loops[4] = {outer, 0, 1, 0};
    EXPECT(d->lpVtbl->SetRenderTarget(d, 0, target) == D3D_OK);
    EXPECT(d->lpVtbl->SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(d->lpVtbl->SetRenderState(d, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(d->lpVtbl->SetFVF(d, D3DFVF_XYZ) == D3D_OK);
    EXPECT(d->lpVtbl->SetVertexShader(d, s->vs) == D3D_OK);
    EXPECT(d->lpVtbl->SetPixelShader(d, s->ps) == D3D_OK);
    EXPECT(d->lpVtbl->SetPixelShaderConstantF(d, 0, colour, 1) == D3D_OK);
    EXPECT(d->lpVtbl->SetPixelShaderConstantI(d, 1, loops, 1) == D3D_OK);
    EXPECT(d->lpVtbl->BeginScene(d) == D3D_OK);
    for (int k = 0; k < 8; ++k) EXPECT(d->lpVtbl->DrawPrimitiveUP(d, D3DPT_TRIANGLELIST, 1, triangle, sizeof triangle[0]) == D3D_OK);
    EXPECT(d->lpVtbl->EndScene(d) == D3D_OK);
    EXPECT(s->event->lpVtbl->Issue(s->event, D3DISSUE_END) == D3D_OK);
    HRESULT hr = s->event->lpVtbl->GetData(s->event, NULL, 0, D3DGETDATA_FLUSH);
    EXPECT(hr == S_OK || hr == S_FALSE);
    return 0;
}

// Reads `source` back (GetRenderTargetData into `sysmem`, of its format) and answers its far corner's texel.
static unsigned read9(struct side9 *s, IDirect3DSurface9 *source, IDirect3DSurface9 *sysmem) {
    if (s->d->lpVtbl->GetRenderTargetData(s->d, source, sysmem) != D3D_OK) return 0xdeadbeef;
    D3DLOCKED_RECT locked;
    if (sysmem->lpVtbl->LockRect(sysmem, &locked, NULL, D3DLOCK_READONLY) != D3D_OK) return 0xdeadbeef;
    unsigned texel = ((const unsigned *)((const unsigned char *)locked.pBits + (SIDE - 1) * locked.Pitch))[SIDE - 1];
    sysmem->lpVtbl->UnlockRect(sysmem);
    return texel;
}

static IDirect3DSurface9 *level0(IDirect3DTexture9 *texture) {
    IDirect3DSurface9 *surface = NULL;
    return texture->lpVtbl->GetSurfaceLevel(texture, 0, &surface) == D3D_OK ? surface : NULL;
}

// A D3D11 device with what it draws and reads with (tests/d3d11/sharing.c's).
struct side11 {
    ID3D11Device *d;
    ID3D11DeviceContext *c;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11Buffer *cb;
    ID3D11Texture2D *staging;
};

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/sharing.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *bytes = malloc(*size);
    if (fread(bytes, 1, *size, f) != *size) { free(bytes); bytes = NULL; }
    fclose(f);
    return bytes;
}

static int make_side11(struct side11 *s) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    memset(s, 0, sizeof(*s));
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &s->d, NULL, &s->c) == S_OK);
    size_t n = 0;
    void *code = load("vs_main", &n);
    EXPECT(code && s->d->lpVtbl->CreateVertexShader(s->d, code, n, NULL, &s->vs) == S_OK);
    free(code);
    code = load("ps_slow", &n);
    EXPECT(code && s->d->lpVtbl->CreatePixelShader(s->d, code, n, NULL, &s->ps) == S_OK);
    free(code);
    D3D11_BUFFER_DESC bd = {32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    EXPECT(s->d->lpVtbl->CreateBuffer(s->d, &bd, NULL, &s->cb) == S_OK);
    D3D11_TEXTURE2D_DESC sd = {SIDE, SIDE, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    EXPECT(s->d->lpVtbl->CreateTexture2D(s->d, &sd, NULL, &s->staging) == S_OK);
    return 0;
}

static int drop_side11(struct side11 *s) {
    s->c->lpVtbl->ClearState(s->c);
    s->staging->lpVtbl->Release(s->staging);
    s->cb->lpVtbl->Release(s->cb);
    s->ps->lpVtbl->Release(s->ps);
    s->vs->lpVtbl->Release(s->vs);
    s->c->lpVtbl->Release(s->c);
    EXPECT(s->d->lpVtbl->Release(s->d) == 0);
    return 0;
}

static int draw11(struct side11 *s, ID3D11Texture2D *texture, const float colour[4]) {
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(s->d->lpVtbl->CreateRenderTargetView(s->d, (ID3D11Resource *)texture, NULL, &rtv) == S_OK);
    struct { float colour[4]; unsigned spins, pad[3]; } constants = {{colour[0], colour[1], colour[2], colour[3]}, spins, {0, 0, 0}};
    s->c->lpVtbl->UpdateSubresource(s->c, (ID3D11Resource *)s->cb, 0, NULL, &constants, 0, 0);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    s->c->lpVtbl->OMSetRenderTargets(s->c, 1, &rtv, NULL);
    s->c->lpVtbl->RSSetViewports(s->c, 1, &viewport);
    s->c->lpVtbl->IASetPrimitiveTopology(s->c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    s->c->lpVtbl->VSSetShader(s->c, s->vs, NULL, 0);
    s->c->lpVtbl->PSSetShader(s->c, s->ps, NULL, 0);
    s->c->lpVtbl->PSSetConstantBuffers(s->c, 0, 1, &s->cb);
    for (int k = 0; k < 8; ++k) s->c->lpVtbl->Draw(s->c, 3, 0);
    s->c->lpVtbl->OMSetRenderTargets(s->c, 0, NULL, NULL);
    s->c->lpVtbl->Flush(s->c);
    rtv->lpVtbl->Release(rtv);
    return 0;
}

static unsigned read11(struct side11 *s, ID3D11Texture2D *texture) {
    s->c->lpVtbl->CopyResource(s->c, (ID3D11Resource *)s->staging, (ID3D11Resource *)texture);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (s->c->lpVtbl->Map(s->c, (ID3D11Resource *)s->staging, 0, D3D11_MAP_READ, 0, &mapped) != S_OK) return 0xdeadbeef;
    unsigned texel = ((const unsigned *)((const unsigned char *)mapped.pData + (SIDE - 1) * mapped.RowPitch))[SIDE - 1];
    s->c->lpVtbl->Unmap(s->c, (ID3D11Resource *)s->staging, 0);
    return texel;
}

static ID3D11Texture2D *texture11(struct side11 *s, DXGI_FORMAT format, unsigned misc) {
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, misc};
    ID3D11Texture2D *t = NULL;
    return s->d->lpVtbl->CreateTexture2D(s->d, &td, NULL, &t) == S_OK ? t : NULL;
}

static HANDLE handle11(ID3D11Texture2D *texture) {
    IDXGIResource *resource = NULL;
    HANDLE handle = NULL;
    if (texture->lpVtbl->QueryInterface(texture, &IID_IDXGIResource, (void **)&resource) != S_OK) return NULL;
    if (resource->lpVtbl->GetSharedHandle(resource, &handle) != S_OK) handle = NULL;
    resource->lpVtbl->Release(resource);
    return handle;
}

// Rounds of a 9Ex writer and a 9Ex reader, each through its own surface of one resource (`mask` the texel's bits
// compared: an X8 format's alpha is not).
static int handoff99(struct side9 *writer, IDirect3DSurface9 *written, struct side9 *reader, IDirect3DSurface9 *read, IDirect3DSurface9 *sysmem,
    unsigned mask, const char *what) {
    for (int round = 0; round < 6; ++round) {
        const float *colour = colours[round % 4];
        if (draw9(writer, written, colour)) return 1;
        unsigned got = read9(reader, read, sysmem);
        if ((got & mask) != (argb(colour) & mask)) {
            fprintf(stderr, "%s round %d: read 0x%08x, expected 0x%08x\n", what, round, got, argb(colour));
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D9_TARGET");
    struct side9 a, b;
    if (make_side9(&a) || make_side9(&b)) return 1;
    D3DCAPS9 caps;
    EXPECT(a.d->lpVtbl->GetDeviceCaps(a.d, &caps) == D3D_OK);

#ifdef __APPLE__
    if (where && !strcmp(where, "vulkan")) {
        // MoltenVK exports no memory: sharing is refused.
        EXPECT(!(caps.Caps2 & D3DCAPS2_CANSHARERESOURCE));
        HANDLE handle = NULL;
        IDirect3DTexture9 *t = NULL;
        EXPECT(a.d->lpVtbl->CreateTexture(a.d, SIDE, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &t, &handle) ==
            D3DERR_INVALIDCALL && !t && !handle);
        if (drop_side9(&a) || drop_side9(&b)) return 1;
        printf("sharing: refused on host Vulkan\n");
        return 0;
    }
#else
    (void)where;
#endif
    EXPECT(caps.Caps2 & D3DCAPS2_CANSHARERESOURCE);
    D3DCAPS9 direct_caps;
    EXPECT(a.d3d->lpVtbl->GetDeviceCaps(a.d3d, 0, D3DDEVTYPE_HAL, &direct_caps) == D3D_OK && (direct_caps.Caps2 & D3DCAPS2_CANSHARERESOURCE));

    // 9Ex to 9Ex through a texture, both ways.
    HANDLE handle = NULL;
    IDirect3DTexture9 *ta = NULL, *tb = NULL, *wrong = NULL;
    EXPECT(a.d->lpVtbl->CreateTexture(a.d, SIDE, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &ta, &handle) == D3D_OK);
    EXPECT(handle && ((uintptr_t)handle & 0xc0000000u) == 0xc0000000u && ((uint64_t)(uintptr_t)handle >> 32) == 0);
    HANDLE opened = handle;
    EXPECT(b.d->lpVtbl->CreateTexture(b.d, SIDE, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tb, &opened) == D3D_OK);
    EXPECT(opened == handle);
    D3DSURFACE_DESC level;
    EXPECT(tb->lpVtbl->GetLevelDesc(tb, 0, &level) == D3D_OK && level.Width == SIDE && level.Format == D3DFMT_A8R8G8B8 &&
        level.Usage == D3DUSAGE_RENDERTARGET && level.Pool == D3DPOOL_DEFAULT && tb->lpVtbl->GetLevelCount(tb) == 1);
    // Only the description it was made with opens it.
    EXPECT(b.d->lpVtbl->CreateTexture(b.d, SIDE / 2, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &wrong, &opened) ==
        D3DERR_INVALIDCALL && !wrong);
    EXPECT(b.d->lpVtbl->CreateTexture(b.d, SIDE, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &wrong, &opened) ==
        D3DERR_INVALIDCALL && !wrong);
    EXPECT(b.d->lpVtbl->CreateTexture(b.d, SIDE, SIDE, 0, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &wrong, &opened) ==
        D3DERR_INVALIDCALL && !wrong);
    IDirect3DCubeTexture9 *cube = NULL;
    EXPECT(b.d->lpVtbl->CreateCubeTexture(b.d, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &cube, &opened) ==
        D3DERR_INVALIDCALL && !cube);
    HANDLE forged = (HANDLE)(uintptr_t)0xc0001234u;
    EXPECT(b.d->lpVtbl->CreateTexture(b.d, SIDE, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &wrong, &forged) ==
        D3DERR_INVALIDCALL && !wrong);
    IDirect3DSurface9 *sa = level0(ta), *sb = level0(tb);
    EXPECT(sa && sb);
    if (handoff99(&a, sa, &b, sb, b.sysmem, 0xffffffffu, "9Ex A to B") || handoff99(&b, sb, &a, sa, a.sysmem, 0xffffffffu, "9Ex B to A")) return 1;

    // Through a render target surface, opened as one.
    HANDLE surface_handle = NULL;
    IDirect3DSurface9 *ra = NULL, *rb = NULL, *xsys = NULL;
    EXPECT(a.d->lpVtbl->CreateRenderTarget(a.d, SIDE, SIDE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &ra, &surface_handle) == D3D_OK &&
        surface_handle);
    opened = surface_handle;
    EXPECT(b.d->lpVtbl->CreateRenderTarget(b.d, SIDE, SIDE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rb, &opened) == D3D_OK);
    EXPECT(b.d->lpVtbl->CreateOffscreenPlainSurface(b.d, SIDE, SIDE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &xsys, NULL) == D3D_OK);
    if (handoff99(&a, ra, &b, rb, xsys, 0x00ffffffu, "9Ex surface")) return 1;
    xsys->lpVtbl->Release(xsys);
    ra->lpVtbl->Release(ra);
    rb->lpVtbl->Release(rb);

    // What is not shared.
    HANDLE none = NULL;
    IDirect3DVolumeTexture9 *volume = NULL;
    EXPECT(a.d->lpVtbl->CreateVolumeTexture(a.d, 8, 8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &volume, &none) == D3DERR_INVALIDCALL &&
        !volume && !none);
    EXPECT(a.d->lpVtbl->CreateTexture(a.d, SIDE, SIDE, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &wrong, &none) ==
        D3DERR_INVALIDCALL && !wrong && !none);
    IDirect3DSurface9 *depth = NULL;
    EXPECT(a.d->lpVtbl->CreateDepthStencilSurface(a.d, SIDE, SIDE, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &depth, &none) ==
        D3DERR_INVALIDCALL && !depth && !none);

    // With D3D11: a D3D11 texture written there and read here, and a 9Ex texture written here and read there.
    struct side11 c;
    if (make_side11(&c)) return 1;
    ID3D11Texture2D *t11 = texture11(&c, DXGI_FORMAT_B8G8R8A8_UNORM, MISC_SHARED);
    EXPECT(t11);
    opened = handle11(t11);
    EXPECT(opened);
    IDirect3DTexture9 *t9 = NULL;
    EXPECT(a.d->lpVtbl->CreateTexture(a.d, SIDE, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8B8G8R8, D3DPOOL_DEFAULT, &wrong, &opened) ==
        D3DERR_INVALIDCALL && !wrong);
    EXPECT(a.d->lpVtbl->CreateTexture(a.d, SIDE, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &t9, &opened) == D3D_OK);
    IDirect3DSurface9 *s9 = level0(t9);
    EXPECT(s9);
    for (int round = 0; round < 6; ++round) {
        const float *colour = colours[round % 4];
        if (draw11(&c, t11, colour)) return 1;
        unsigned got = read9(&a, s9, a.sysmem);
        if (got != argb(colour)) { fprintf(stderr, "D3D11 to 9Ex round %d: read 0x%08x, expected 0x%08x\n", round, got, argb(colour)); return 1; }
        if (draw9(&a, s9, colours[(round + 1) % 4])) return 1;
        got = read11(&c, t11);
        if (got != argb(colours[(round + 1) % 4])) {
            fprintf(stderr, "9Ex to D3D11 round %d: read 0x%08x, expected 0x%08x\n", round, got, argb(colours[(round + 1) % 4]));
            return 1;
        }
    }
    s9->lpVtbl->Release(s9);
    t9->lpVtbl->Release(t9);
    t11->lpVtbl->Release(t11);

    // D3D11 opening 9Ex's: its DXGI format and flags; none for a format without a DXGI twin.
    ID3D11Texture2D *o11 = NULL;
    EXPECT(c.d->lpVtbl->OpenSharedResource(c.d, handle, &IID_ID3D11Texture2D, (void **)&o11) == S_OK && o11);
    D3D11_TEXTURE2D_DESC desc;
    o11->lpVtbl->GetDesc(o11, &desc);
    EXPECT(desc.Width == SIDE && desc.Height == SIDE && desc.MipLevels == 1 && desc.ArraySize == 1 && desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM &&
        desc.Usage == D3D11_USAGE_DEFAULT && desc.BindFlags == (D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET) && desc.MiscFlags == MISC_SHARED);
    if (draw9(&a, sa, colours[3])) return 1;
    EXPECT(read11(&c, o11) == argb(colours[3]));
    HANDLE again = NULL;
    EXPECT((again = handle11(o11)) == handle);
    o11->lpVtbl->Release(o11);
    EXPECT(c.d->lpVtbl->OpenSharedResource(c.d, surface_handle, &IID_ID3D11Texture2D, (void **)&o11) == E_INVALIDARG && !o11);
    HANDLE luminance = NULL;
    IDirect3DTexture9 *l8 = NULL;
    EXPECT(a.d->lpVtbl->CreateTexture(a.d, 16, 16, 1, 0, D3DFMT_L8, D3DPOOL_DEFAULT, &l8, &luminance) == D3D_OK && luminance);
    EXPECT(c.d->lpVtbl->OpenSharedResource(c.d, luminance, &IID_ID3D11Texture2D, (void **)&o11) == E_INVALIDARG && !o11);
    l8->lpVtbl->Release(l8);
    HANDLE x8 = NULL;
    IDirect3DTexture9 *tx = NULL;
    EXPECT(a.d->lpVtbl->CreateTexture(a.d, 16, 16, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &tx, &x8) == D3D_OK && x8);
    EXPECT(c.d->lpVtbl->OpenSharedResource(c.d, x8, &IID_ID3D11Texture2D, (void **)&o11) == S_OK && o11);
    o11->lpVtbl->GetDesc(o11, &desc);
    EXPECT(desc.Format == DXGI_FORMAT_B8G8R8X8_UNORM && desc.BindFlags == D3D11_BIND_SHADER_RESOURCE);
    o11->lpVtbl->Release(o11);
    tx->lpVtbl->Release(tx);
    // A keyed mutex's texture is D3D11's and Direct3D 10's alone.
    ID3D11Texture2D *keyed = texture11(&c, DXGI_FORMAT_B8G8R8A8_UNORM, MISC_SHARED_KEYEDMUTEX);
    EXPECT(keyed);
    opened = handle11(keyed);
    EXPECT(a.d->lpVtbl->CreateTexture(a.d, SIDE, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &wrong, &opened) ==
        D3DERR_INVALIDCALL && !wrong);
    keyed->lpVtbl->Release(keyed);
    if (drop_side11(&c)) return 1;

    // Lifetime: B's texture outlives A's and A itself; then the handle opens nothing.
    if (draw9(&a, sa, colours[2])) return 1;
    sa->lpVtbl->Release(sa);
    ta->lpVtbl->Release(ta);
    if (drop_side9(&a)) return 1;
    EXPECT(read9(&b, sb, b.sysmem) == argb(colours[2]));
    if (unbind9(&b)) return 1;
    sb->lpVtbl->Release(sb);
    tb->lpVtbl->Release(tb);
    opened = handle;
    EXPECT(b.d->lpVtbl->CreateTexture(b.d, SIDE, SIDE, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &wrong, &opened) ==
        D3DERR_INVALIDCALL && !wrong);
    if (drop_side9(&b)) return 1;
    printf("sharing: ok\n");
    return 0;
}
