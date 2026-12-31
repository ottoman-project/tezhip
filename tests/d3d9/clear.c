// Tezhip's Direct3D 9 devices: a windowed device on a windowless CAMetalLayer
// (tests/vulkan/layer.m), its present parameters completed from the layer, Clear of the back buffer and of a
// depth-stencil surface, within the viewport, the scissor rectangle and given rectangles, read back with
// GetRenderTargetData into a SYSTEMMEM surface and through a lockable render target's LockRect; the device's
// references as its surfaces and swap chain take them; Present into the layer, whose drawable is read back;
// a D3DCREATE_MULTITHREADED device, which answers through the vtable that takes its lock; and Present's window
// override, into other windows' layers in turn.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"
#include "../scene/model.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);
unsigned long layer_vended(void *layer);
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height);

/* The GPU's own vendor: Apple's but on Linux. */
#if defined(__linux__) || defined(HOST_LINUX)
#define GPU_VENDOR(id) ((id) == 0x10de || (id) == 0x1002 || (id) == 0x8086)
#else
#define GPU_VENDOR(id) ((id) == 0x106b)
#endif
#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static ULONG refs(IUnknown *object) { object->lpVtbl->AddRef(object); return object->lpVtbl->Release(object); }

// The back buffer's pixel (x, y) as 0xAARRGGBB, its alpha ignored (X8R8G8B8).
static int read_back(IDirect3DDevice9 *device, uint32_t *pixels, UINT width, UINT height) {
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, width, height, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    EXPECT(locked.Pitch >= (INT)(width * 4));
    for (UINT y = 0; y < height; y++)
        for (UINT x = 0; x < width; x++)
            pixels[y * width + x] = ((const uint32_t *)((const uint8_t *)locked.pBits + y * locked.Pitch))[x] & 0x00ffffffu;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3DERR_INVALIDCALL);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    return 0;
}

static int run(IDirect3D9 *d3d, HWND window, void *layer, DWORD flags) {
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.EnableAutoDepthStencil = TRUE;
    parameters.AutoDepthStencilFormat = D3DFMT_D24S8;
    IDirect3DDevice9 *device = NULL;
    // Fullscreen is not offered without a system window; neither is a device without a vertex processing kind.
    parameters.Windowed = FALSE;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, flags, &parameters, &device) == D3DERR_NOTAVAILABLE && device == NULL);
    // An invalid swap effect is refused first, as Windows checks it before anything else.
    {
        D3DSWAPEFFECT effect = parameters.SwapEffect;
        parameters.SwapEffect = 0;
        EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, flags, &parameters, &device) == D3DERR_INVALIDCALL && device == NULL);
        parameters.SwapEffect = effect;
    }
    parameters.Windowed = TRUE;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, flags & ~D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) ==
        D3DERR_INVALIDCALL);
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, flags, &parameters, &device) == D3D_OK && device != NULL);
    // The back buffer took the layer's size, the display format and one buffer.
    EXPECT(parameters.BackBufferWidth == 8 && parameters.BackBufferHeight == 4);
    EXPECT(parameters.BackBufferFormat == D3DFMT_X8R8G8B8 && parameters.BackBufferCount == 1);
    EXPECT(refs((IUnknown *)device) == 1);
    D3DVIEWPORT9 viewport;
    EXPECT(device->lpVtbl->GetViewport(device, &viewport) == D3D_OK && viewport.Width == 8 && viewport.Height == 4 && viewport.MaxZ == 1);
    DWORD state = 0;
    EXPECT(device->lpVtbl->GetRenderState(device, D3DRS_ZENABLE, &state) == D3D_OK && state == D3DZB_TRUE);

    // A back buffer holds the device while it is held.
    IDirect3DSurface9 *back = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(refs((IUnknown *)device) == 2);
    D3DSURFACE_DESC desc;
    EXPECT(back->lpVtbl->GetDesc(back, &desc) == D3D_OK && desc.Width == 8 && desc.Usage == D3DUSAGE_RENDERTARGET && desc.Pool == D3DPOOL_DEFAULT);
    IDirect3DSwapChain9 *chain = NULL;
    EXPECT(back->lpVtbl->GetContainer(back, &IID_IDirect3DSwapChain9, (void **)&chain) == D3D_OK && chain != NULL);
    chain->lpVtbl->Release(chain);
    EXPECT(back->lpVtbl->Release(back) == 0);
    EXPECT(refs((IUnknown *)device) == 1);

    // Clear of the whole back buffer, then of rectangles.
    uint32_t pixels[32];
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xff336699, 1, 0) == D3D_OK);
    if (read_back(device, pixels, 8, 4)) return 1;
    for (int i = 0; i < 32; i++) EXPECT(pixels[i] == 0x336699);
    // Presented into the layer (a readback waits for the present before it).
    unsigned long before = layer_vended(layer);
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3D_OK);
    if (read_back(device, pixels, 8, 4)) return 1;
    EXPECT(layer_vended(layer) == before + 1);
    uint8_t shown[4 * 32];
    EXPECT(layer_presented(layer, shown, 8, 4) == 0);
    for (int i = 0; i < 32; i++) EXPECT(shown[4 * i] == 0x99 && shown[4 * i + 1] == 0x66 && shown[4 * i + 2] == 0x33);
    D3DRECT rect = { 2, 1, 6, 3 };
    EXPECT(device->lpVtbl->Clear(device, 1, &rect, D3DCLEAR_TARGET, 0xff00ff00, 1, 0) == D3D_OK);
    // Rectangles with a count of 0 clear nothing.
    EXPECT(device->lpVtbl->Clear(device, 0, &rect, D3DCLEAR_TARGET, 0xffff0000, 1, 0) == D3D_OK);
    if (read_back(device, pixels, 8, 4)) return 1;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 8; x++) EXPECT(pixels[y * 8 + x] == (x >= 2 && x < 6 && y >= 1 && y < 3 ? 0x00ff00u : 0x336699u));
    // Within the viewport, then within the scissor rectangle.
    D3DVIEWPORT9 right = { 4, 0, 4, 4, 0, 1 };
    EXPECT(device->lpVtbl->SetViewport(device, &right) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xffffffff, 1, 0) == D3D_OK);
    // A viewport past the target is taken, as Windows takes it (clearing within the target), and one of no size
    // refused.
    D3DVIEWPORT9 outside = { 6, 0, 4, 4, 0, 1 }, empty = { 0, 0, 0, 4, 0, 1 };
    EXPECT(device->lpVtbl->SetViewport(device, &outside) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xffffffff, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetViewport(device, &empty) == D3DERR_INVALIDCALL);
    D3DVIEWPORT9 all = { 0, 0, 8, 4, 0, 1 };
    EXPECT(device->lpVtbl->SetViewport(device, &all) == D3D_OK);
    RECT scissor = { 0, 0, 1, 1 };
    EXPECT(device->lpVtbl->SetScissorRect(device, &scissor) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SCISSORTESTENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SCISSORTESTENABLE, FALSE) == D3D_OK);
    if (read_back(device, pixels, 8, 4)) return 1;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 8; x++) {
            uint32_t want = x >= 4 ? 0xffffffu : x >= 2 && y >= 1 && y < 3 ? 0x00ff00u : 0x336699u;
            if (x == 0 && y == 0) want = 0;
            EXPECT(pixels[y * 8 + x] == want);
        }
    // A count with no rectangles clears as no rectangles would: all of it.
    EXPECT(device->lpVtbl->Clear(device, 1, NULL, D3DCLEAR_TARGET, 0xffffff00, 1, 0) == D3D_OK);
    if (read_back(device, pixels, 8, 4)) return 1;
    for (int k = 0; k < 32; k++) EXPECT(pixels[k] == 0xffff00u);
    // Stencil needs a format with stencil; depth and stencil need a depth-stencil surface.
    EXPECT(device->lpVtbl->SetDepthStencilSurface(device, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_ZBUFFER, 0, 1, 0) == D3DERR_INVALIDCALL);
    IDirect3DSurface9 *depth = NULL;
    EXPECT(device->lpVtbl->CreateDepthStencilSurface(device, 8, 4, D3DFMT_D16, D3DMULTISAMPLE_NONE, 0, FALSE, &depth, NULL) == D3D_OK);
    EXPECT(refs((IUnknown *)device) == 2);
    EXPECT(device->lpVtbl->SetDepthStencilSurface(device, depth) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_STENCIL, 0, 1, 0) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_ZBUFFER, 0, 0.5f, 0) == D3D_OK);
    // A bound surface stays when released, without holding the device.
    EXPECT(depth->lpVtbl->Release(depth) == 0);
    EXPECT(refs((IUnknown *)device) == 1);
    IDirect3DSurface9 *bound = NULL;
    EXPECT(device->lpVtbl->GetDepthStencilSurface(device, &bound) == D3D_OK && bound == depth);
    EXPECT(refs((IUnknown *)device) == 2);
    EXPECT(bound->lpVtbl->Release(bound) == 0);

    // A lockable render target: bound as target 0 (the viewport resets to it), cleared and locked.
    IDirect3DSurface9 *target = NULL;
    EXPECT(device->lpVtbl->CreateRenderTarget(device, 4, 2, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, TRUE, &target, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderTarget(device, 4, target) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetRenderTarget(device, 0, NULL) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetRenderTarget(device, 0, target) == D3D_OK);
    EXPECT(device->lpVtbl->GetViewport(device, &viewport) == D3D_OK && viewport.Width == 4 && viewport.Height == 2);
    EXPECT(device->lpVtbl->SetDepthStencilSurface(device, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0x80402010, 1, 0) == D3D_OK);
    D3DLOCKED_RECT locked;
    RECT part = { 1, 1, 3, 2 };
    EXPECT(target->lpVtbl->LockRect(target, &locked, &part, D3DLOCK_READONLY) == D3D_OK);
    EXPECT(((const uint32_t *)locked.pBits)[0] == 0x80402010u && ((const uint32_t *)locked.pBits)[1] == 0x80402010u);
    EXPECT(target->lpVtbl->LockRect(target, &locked, NULL, 0) == D3DERR_INVALIDCALL);
    EXPECT(target->lpVtbl->UnlockRect(target) == D3D_OK);
    // Written through a lock, read back through another.
    EXPECT(target->lpVtbl->LockRect(target, &locked, NULL, 0) == D3D_OK);
    ((uint32_t *)locked.pBits)[0] = 0x11223344u;
    EXPECT(target->lpVtbl->UnlockRect(target) == D3D_OK);
    EXPECT(target->lpVtbl->LockRect(target, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    EXPECT(((const uint32_t *)locked.pBits)[0] == 0x11223344u && ((const uint32_t *)locked.pBits)[1] == 0x80402010u);
    EXPECT(target->lpVtbl->UnlockRect(target) == D3D_OK);
    // Attachments of different sizes clear whole, each at its own size, when the viewport covers them: a 4x4 second
    // target and a 4x4 lockable depth surface beside the 4x2 first.
    {
        IDirect3DSurface9 *tall = NULL, *lockable = NULL;
        EXPECT(device->lpVtbl->CreateRenderTarget(device, 4, 4, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, TRUE, &tall, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->CreateDepthStencilSurface(device, 4, 4, D3DFMT_D16_LOCKABLE, D3DMULTISAMPLE_NONE, 0, FALSE, &lockable, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderTarget(device, 1, tall) == D3D_OK);
        EXPECT(device->lpVtbl->SetDepthStencilSurface(device, lockable) == D3D_OK);
        D3DVIEWPORT9 wide = {0, 0, 640, 640, 0, 1};
        EXPECT(device->lpVtbl->SetViewport(device, &wide) == D3D_OK);
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff00ff00, 0.5f, 0) == D3D_OK);
        EXPECT(tall->lpVtbl->LockRect(tall, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++) EXPECT(((const uint32_t *)((const uint8_t *)locked.pBits + y * locked.Pitch))[x] == 0xff00ff00u);
        EXPECT(tall->lpVtbl->UnlockRect(tall) == D3D_OK);
        EXPECT(lockable->lpVtbl->LockRect(lockable, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++) {
                int d = ((const uint16_t *)((const uint8_t *)locked.pBits + y * locked.Pitch))[x];
                EXPECT(d >= 0x7ffd && d <= 0x8001);
            }
        EXPECT(lockable->lpVtbl->UnlockRect(lockable) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderTarget(device, 1, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->SetDepthStencilSurface(device, NULL) == D3D_OK);
        lockable->lpVtbl->Release(lockable);
        tall->lpVtbl->Release(tall);
    }
    // A render target not made lockable does not lock.
    IDirect3DSurface9 *closed = NULL;
    EXPECT(device->lpVtbl->CreateRenderTarget(device, 4, 2, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &closed, NULL) == D3D_OK);
    EXPECT(closed->lpVtbl->LockRect(closed, &locked, NULL, 0) == D3DERR_INVALIDCALL);
    closed->lpVtbl->Release(closed);
    IDirect3DSurface9 *first = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &first) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderTarget(device, 0, first) == D3D_OK);
    first->lpVtbl->Release(first);
    EXPECT(target->lpVtbl->Release(target) == 0);

    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->Release(device) == 0);
    return 0;
}

// An R5G6B5 back buffer, presented through a B8G8R8A8 image it is blitted into first: 0x336699 quantized to
// 5-6-5 is (49, 101, 156), within a step.
static int present_565(IDirect3D9 *d3d, HWND window, void *layer) {
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferFormat = D3DFMT_R5G6B5;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff336699, 1, 0) == D3D_OK);
    unsigned long before = layer_vended(layer);
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3D_OK);
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, 8, 4, D3DFMT_R5G6B5, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    EXPECT(((const uint16_t *)locked.pBits)[0] == ((6 << 11) | (25 << 5) | 19));
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    EXPECT(layer_vended(layer) == before + 1);
    uint8_t shown[4 * 32];
    EXPECT(layer_presented(layer, shown, 8, 4) == 0);
    for (int i = 0; i < 32; i++) {
        int b = shown[4 * i], g = shown[4 * i + 1], r = shown[4 * i + 2];
        EXPECT(r >= 48 && r <= 50 && g >= 100 && g <= 102 && b >= 155 && b <= 157);
    }
    EXPECT(device->lpVtbl->Release(device) == 0);
    return 0;
}

// Clears in the middle of drawing: of depth, stencil or the target alone, which go on inside the open pass, whole, within
// the viewport and the scissor rectangle, and in rectangles; with an occlusion query counting, which counts no clear. Random orders of
// them and of draws testing depth and stencil, beside the same on the CPU (tests/scene/model.h).
static int mid_clears(IDirect3D9 *d3d, HWND window) {
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = SIDE;
    parameters.BackBufferHeight = SIDE;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    parameters.EnableAutoDepthStencil = TRUE;
    parameters.AutoDepthStencilFormat = D3DFMT_D24S8;
    IDirect3DDevice9 *d = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &d) == D3D_OK);
    IDirect3DQuery9 *query = NULL;
    EXPECT(d->lpVtbl->CreateQuery(d, D3DQUERYTYPE_OCCLUSION, &query) == D3D_OK);
    EXPECT(d->lpVtbl->SetFVF(d, D3DFVF_XYZRHW | D3DFVF_DIFFUSE) == D3D_OK);
    d->lpVtbl->SetRenderState(d, D3DRS_LIGHTING, FALSE);
    d->lpVtbl->SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE);
    d->lpVtbl->SetTextureStageState(d, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    d->lpVtbl->SetTextureStageState(d, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    static Model m;
    static const int layers[SLOTS] = {0, -1};
    for (int round = 0; round < 40; round++) {
        EXPECT(d->lpVtbl->BeginScene(d) == D3D_OK);
        int counting = 0;
        unsigned counted = 0;
        // The last steps show the stencil's values.
        for (int step = 0; step < 35; step++) {
            const int first = step == 0, shows = step >= 32;
            const unsigned kind = first ? 5 : shows ? 0 : pick(10);
            const Area view = first || shows || pick(3) ? whole_area : pick_area(), cut = pick_area();
            const int scissors = !first && !shows && pick(4) == 0;
            const D3DVIEWPORT9 viewport = {(DWORD)view.x0, (DWORD)view.y0, (DWORD)(view.x1 - view.x0), (DWORD)(view.y1 - view.y0), 0, 1};
            const RECT scissor = {cut.x0, cut.y0, cut.x1, cut.y1};
            EXPECT(d->lpVtbl->SetViewport(d, &viewport) == D3D_OK && d->lpVtbl->SetScissorRect(d, &scissor) == D3D_OK);
            d->lpVtbl->SetRenderState(d, D3DRS_SCISSORTESTENABLE, scissors);
            const Area within = scissors ? meet(view, cut) : view;
            const uint32_t color = pick_color();
            const D3DCOLOR argb = (color & 0xff00ff00u) | (color >> 16 & 0xff) | (color & 0xff) << 16;
            const float z = shows ? 0 : pick_depth();
            if (kind < 5) {
                const Tests t = {shows ? 0 : (int)pick(2), shows ? 2 : (int)pick(3), shows ? (unsigned)(step - 32) : pick(3)};
                d->lpVtbl->SetRenderState(d, D3DRS_ZENABLE, t.depth);
                d->lpVtbl->SetRenderState(d, D3DRS_ZFUNC, D3DCMP_LESS);
                d->lpVtbl->SetRenderState(d, D3DRS_STENCILENABLE, t.stencil != 0);
                d->lpVtbl->SetRenderState(d, D3DRS_STENCILFUNC, t.stencil == 1 ? D3DCMP_ALWAYS : D3DCMP_EQUAL);
                d->lpVtbl->SetRenderState(d, D3DRS_STENCILPASS, t.stencil == 1 ? D3DSTENCILOP_REPLACE : D3DSTENCILOP_KEEP);
                d->lpVtbl->SetRenderState(d, D3DRS_STENCILREF, t.reference);
                const float l = -0.5f, r = SIDE - 0.5f;
                const struct { float x, y, z, w; D3DCOLOR color; } corners[4] = {{l, l, z, 1, argb}, {r, l, z, 1, argb}, {l, r, z, 1, argb}, {r, r, z, 1, argb}};
                EXPECT(d->lpVtbl->DrawPrimitiveUP(d, D3DPT_TRIANGLESTRIP, 2, corners, sizeof corners[0]) == D3D_OK);
                const uint32_t colors[SLOTS] = {argb, 0};
                counted += model_draw(&m, layers, 0, within, t, z, colors);
            } else if (kind < 9) {
                const DWORD flags = first ? D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL : 1 + pick(7);
                const DWORD count = first ? 0 : pick(3), stencil = pick(3);
                const Area areas[2] = {pick_area(), pick_area()};
                const D3DRECT rects[2] = {{areas[0].x0, areas[0].y0, areas[0].x1, areas[0].y1}, {areas[1].x0, areas[1].y0, areas[1].x1, areas[1].y1}};
                EXPECT(d->lpVtbl->Clear(d, count, count ? rects : NULL, flags, argb, z, stencil) == D3D_OK);
                for (DWORD k = 0; k < (count ? count : 1); k++) {
                    const Area area = count ? meet(within, areas[k]) : within;
                    if (flags & D3DCLEAR_TARGET) model_clear_color(&m, 0, 0, area, argb);
                    model_clear_depth(&m, 0, area, (flags & D3DCLEAR_ZBUFFER ? 1 : 0) | (flags & D3DCLEAR_STENCIL ? 2 : 0), z, stencil);
                }
            } else if (!counting) {
                EXPECT(query->lpVtbl->Issue(query, D3DISSUE_BEGIN) == D3D_OK);
                counting = 1, counted = 0;
            } else {
                EXPECT(query->lpVtbl->Issue(query, D3DISSUE_END) == D3D_OK);
                counting = 0;
                DWORD samples = 0;
                HRESULT hr;
                while ((hr = query->lpVtbl->GetData(query, &samples, sizeof samples, D3DGETDATA_FLUSH)) == S_FALSE) {}
                EXPECT(hr == S_OK);
                if (samples != counted) {
                    fprintf(stderr, "round %d step %d: %u samples, expected %u\n", round, step, (unsigned)samples, counted);
                    return 1;
                }
            }
        }
        if (counting) query->lpVtbl->Issue(query, D3DISSUE_END);
        EXPECT(d->lpVtbl->EndScene(d) == D3D_OK);
        uint32_t pixels[PIXELS];
        if (read_back(d, pixels, SIDE, SIDE)) return 1;
        char what[32];
        snprintf(what, sizeof what, "clears between draws, round %d", round);
        if (!same_colors(what, &m, 0, 0, pixels, SIDE * 4, 0xffffff)) return 1;
    }
    query->lpVtbl->Release(query);
    EXPECT(d->lpVtbl->Release(d) == 0);
    return 0;
}

// The first texel's B, G and R presented into `layer`, as 0xRRGGBB (0 for none).
static uint32_t shown_color(void *layer) {
    uint8_t shown[4 * 32];
    if (layer_presented(layer, shown, 8, 4) != 0) return 0;
    return ((uint32_t)shown[2] << 16) | ((uint32_t)shown[1] << 8) | shown[0];
}

// Present's window override: a frame shown in another window's layer, the device's window keeping its own, three
// windows in turn (each its own presentation, made once); a windowless device presents through an override; a
// window Tezhip does not know is refused.
static int present_override(IDirect3D9 *d3d, HWND window, void *layer) {
    void *layers[2] = {layer_metal(8, 4), layer_metal(8, 4)};
    HWND others[2] = {NULL, NULL};
    for (int k = 0; k < 2; k++) EXPECT(tezhip_d3d9_window_from_layer(layers[k], &others[k]) == S_OK);
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = 8;
    parameters.BackBufferHeight = 4;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);
    uint32_t pixels[32];
    const struct { D3DCOLOR color; int into; } frames[] = {
        {0xffff0000, 0}, {0xff00ff00, -1}, {0xff0000ff, 1}, {0xffffffff, 0}, {0xff808080, -1},
    };
    uint32_t expected[3] = {0, 0, 0};   // the device's window, others[0], others[1]
    void *all[3] = {layer, layers[0], layers[1]};
    for (unsigned i = 0; i < sizeof frames / sizeof frames[0]; i++) {
        unsigned long vended[3];
        for (int k = 0; k < 3; k++) vended[k] = layer_vended(all[k]);
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, frames[i].color, 1, 0) == D3D_OK);
        EXPECT(device->lpVtbl->Present(device, NULL, NULL, frames[i].into < 0 ? NULL : others[frames[i].into], NULL) == D3D_OK);
        if (read_back(device, pixels, 8, 4)) return 1;
        const int shown = frames[i].into + 1;
        expected[shown] = frames[i].color & 0xffffff;
        for (int k = 0; k < 3; k++) {
            EXPECT(layer_vended(all[k]) == vended[k] + (k == shown ? 1u : 0u));
            if (expected[k] != 0 && shown_color(all[k]) != expected[k]) {
                fprintf(stderr, "frame %u: layer %d shows %06x, expected %06x\n", i, k, shown_color(all[k]), expected[k]);
                return 1;
            }
        }
    }
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, (HWND)(uintptr_t)0x1234, NULL) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->Release(device) == 0);

    // A windowless device (no device or focus window) presents through an override alone.
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.BackBufferWidth = 8;
    parameters.BackBufferHeight = 4;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, NULL, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff123456, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, others[1], NULL) == D3D_OK);
    if (read_back(device, pixels, 8, 4)) return 1;
    EXPECT(shown_color(layers[1]) == 0x123456);
    EXPECT(device->lpVtbl->Release(device) == 0);
    for (int k = 0; k < 2; k++) {
        EXPECT(tezhip_d3d9_window_release(others[k]) == S_OK);
        layer_release(layers[k]);
    }
    return 0;
}

int main(void) {
    void *layer = layer_metal(8, 4);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK && window != NULL);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    EXPECT(d3d != NULL);
    D3DCAPS9 caps;
    EXPECT(d3d->lpVtbl->GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps) == D3D_OK && caps.NumSimultaneousRTs == 4);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, D3DFMT_A8R8G8B8) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D24S8) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, D3DFMT_L8) ==
        D3DERR_NOTAVAILABLE);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT5) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_P8) == D3DERR_NOTAVAILABLE);
    EXPECT(d3d->lpVtbl->CheckDeviceType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, TRUE) == D3D_OK);
#ifdef _WIN32
    EXPECT(d3d->lpVtbl->CheckDeviceType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, FALSE) == D3D_OK);
#else
    EXPECT(d3d->lpVtbl->CheckDeviceType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, FALSE) == D3DERR_NOTAVAILABLE);
#endif
    // Windowed: not on an A2R10G10B10 display (a fullscreen format), nor with a back buffer that does not render.
    EXPECT(d3d->lpVtbl->CheckDeviceType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_A2R10G10B10, D3DFMT_UNKNOWN, TRUE) == D3DERR_NOTAVAILABLE);
    EXPECT(d3d->lpVtbl->CheckDeviceType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A2R10G10B10, TRUE) == D3DERR_NOTAVAILABLE);
    EXPECT(d3d->lpVtbl->CheckDeviceType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_R5G6B5, TRUE) == D3D_OK);
    D3DADAPTER_IDENTIFIER9 identifier;
    EXPECT(d3d->lpVtbl->GetAdapterIdentifier(d3d, 0, 0, &identifier) == D3D_OK && GPU_VENDOR(identifier.VendorId));
    EXPECT(strncmp(identifier.Description, "Tezhip ", 6) == 0);
    if (run(d3d, window, layer, D3DCREATE_HARDWARE_VERTEXPROCESSING)) return 1;
    if (run(d3d, window, layer, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED)) return 1;
    if (mid_clears(d3d, window)) return 1;
    if (present_565(d3d, window, layer)) return 1;
    if (present_override(d3d, window, layer)) return 1;
    EXPECT(d3d->lpVtbl->Release(d3d) == 0);
    EXPECT(tezhip_d3d9_window_release(window) == S_OK);
    layer_release(layer);
    printf("d3d9 clear: ok\n");
    return 0;
}
