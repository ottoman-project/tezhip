// Tezhip's Direct3D 9 Reset and ResetEx: Reset is refused while the program holds a DEFAULT-pool
// resource or a state block (the device then answers D3DERR_DEVICENOTRESET and Present D3DERR_DEVICELOST until a
// Reset works); MANAGED and SYSTEMMEM resources do not block it, nor does ResetEx. A Reset makes the back buffer and
// depth-stencil surface anew at the new size, returns every state to its default and every binding to none (a 9Ex
// device keeps them), and the device draws and presents at the new size; MANAGED textures survive it.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static D3DPRESENT_PARAMETERS parameters_for(HWND window, UINT size, BOOL depth) {
    D3DPRESENT_PARAMETERS p;
    memset(&p, 0, sizeof p);
    p.Windowed = TRUE;
    p.SwapEffect = D3DSWAPEFFECT_DISCARD;
    p.hDeviceWindow = window;
    p.BackBufferWidth = size;
    p.BackBufferHeight = size;
    p.BackBufferFormat = D3DFMT_X8R8G8B8;
    p.EnableAutoDepthStencil = depth;
    p.AutoDepthStencilFormat = D3DFMT_D24S8;
    return p;
}

struct vertex { float x, y, z, rhw; DWORD color; float u, v; };

// A quad over a `size`-pixel target, then the pixel at (x, y).
static int draw_and_read(IDirect3DDevice9 *device, UINT size, int x, int y, uint32_t *pixel) {
    const float l = -0.5f, r = size - 0.5f;
    const struct vertex q[4] = {{l, l, 0.5f, 1, 0xff00ff00, 0, 0}, {r, l, 0.5f, 1, 0xff00ff00, 1, 0}, {l, r, 0.5f, 1, 0xff00ff00, 0, 1},
        {r, r, 0.5f, 1, 0xff00ff00, 1, 1}};
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, size, size, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    *pixel = ((const uint32_t *)((const uint8_t *)locked.pBits + y * locked.Pitch))[x] & 0xffffff;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    return 0;
}

int main(void) {
    void *layer = layer_metal(16, 16);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS parameters = parameters_for(window, 8, TRUE);
    IDirect3DDevice9 *device = NULL;
    // A NULL device window stays NULL in the caller's parameters; the swap chain's name the focus window.
    parameters.hDeviceWindow = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);
    EXPECT(parameters.hDeviceWindow == NULL);
    {
        IDirect3DSwapChain9 *chain = NULL;
        D3DPRESENT_PARAMETERS kept;
        EXPECT(device->lpVtbl->GetSwapChain(device, 0, &chain) == D3D_OK);
        EXPECT(chain->lpVtbl->GetPresentParameters(chain, &kept) == D3D_OK && kept.hDeviceWindow == window);
        chain->lpVtbl->Release(chain);
    }
    EXPECT(device->lpVtbl->TestCooperativeLevel(device) == D3D_OK);

    // Some state and bindings to lose, and a MANAGED texture (red) to keep.
    IDirect3DTexture9 *managed = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &managed, NULL) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(managed->lpVtbl->LockRect(managed, 0, &locked, NULL, 0) == D3D_OK);
    *(uint32_t *)locked.pBits = 0xffff0000;
    EXPECT(managed->lpVtbl->UnlockRect(managed, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)managed) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    D3DVIEWPORT9 small = {1, 1, 4, 4, 0, 1};
    EXPECT(device->lpVtbl->SetViewport(device, &small) == D3D_OK);

    // A DEFAULT render target held: refused, and the device waits to be reset.
    IDirect3DSurface9 *target = NULL;
    EXPECT(device->lpVtbl->CreateRenderTarget(device, 8, 8, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL) == D3D_OK);
    parameters = parameters_for(window, 16, TRUE);
    EXPECT(device->lpVtbl->Reset(device, &parameters) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->TestCooperativeLevel(device) == D3DERR_DEVICENOTRESET);
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3DERR_DEVICELOST);
    target->lpVtbl->Release(target);
    // A state block blocks it too; SYSTEMMEM and MANAGED resources do not.
    IDirect3DStateBlock9 *block = NULL;
    EXPECT(device->lpVtbl->CreateStateBlock(device, D3DSBT_ALL, &block) == D3D_OK);
    EXPECT(device->lpVtbl->Reset(device, &parameters) == D3DERR_INVALIDCALL);
    block->lpVtbl->Release(block);
    IDirect3DVertexBuffer9 *system = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, 64, 0, 0, D3DPOOL_SYSTEMMEM, &system, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->Reset(device, &parameters) == D3D_OK);
    system->lpVtbl->Release(system);
    EXPECT(device->lpVtbl->TestCooperativeLevel(device) == D3D_OK);

    // The new size, the defaults, no bindings.
    IDirect3DSurface9 *back = NULL, *depth = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    D3DSURFACE_DESC desc;
    EXPECT(back->lpVtbl->GetDesc(back, &desc) == D3D_OK && desc.Width == 16 && desc.Height == 16);
    back->lpVtbl->Release(back);
    EXPECT(device->lpVtbl->GetDepthStencilSurface(device, &depth) == D3D_OK);
    EXPECT(depth->lpVtbl->GetDesc(depth, &desc) == D3D_OK && desc.Width == 16);
    depth->lpVtbl->Release(depth);
    D3DVIEWPORT9 viewport;
    EXPECT(device->lpVtbl->GetViewport(device, &viewport) == D3D_OK && viewport.X == 0 && viewport.Width == 16 && viewport.Height == 16);
    DWORD value = 0;
    EXPECT(device->lpVtbl->GetRenderState(device, D3DRS_CULLMODE, &value) == D3D_OK && value == D3DCULL_CCW);
    EXPECT(device->lpVtbl->GetRenderState(device, D3DRS_LIGHTING, &value) == D3D_OK && value == TRUE);
    EXPECT(device->lpVtbl->GetRenderState(device, D3DRS_ZENABLE, &value) == D3D_OK && value == D3DZB_TRUE);
    IDirect3DBaseTexture9 *bound = (IDirect3DBaseTexture9 *)(uintptr_t)1;
    EXPECT(device->lpVtbl->GetTexture(device, 0, &bound) == D3D_OK && bound == NULL);
    // It draws at the new size (lit green, unlit: lighting is on again with no lights), presents, and the MANAGED
    // texture still samples red.
    uint32_t pixel = 0;
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    if (draw_and_read(device, 16, 15, 15, &pixel)) return 1;
    EXPECT(pixel == 0x00ff00);
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)managed) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
    if (draw_and_read(device, 16, 8, 8, &pixel)) return 1;
    EXPECT(pixel == 0xff0000);
    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    // The swap chain stays the same object; a back buffer held across a Reset stays valid (at its old size).
    IDirect3DSwapChain9 *before = NULL, *after = NULL;
    EXPECT(device->lpVtbl->GetSwapChain(device, 0, &before) == D3D_OK);
    before->lpVtbl->Release(before);
    IDirect3DSurface9 *kept = NULL;
    // A back buffer counts its own references: the first holds the device, not the swap chain; released past 0, 0.
    ULONG chain_refs = before->lpVtbl->AddRef(before) - 1;
    before->lpVtbl->Release(before);
    ULONG device_refs = device->lpVtbl->AddRef(device) - 1;
    device->lpVtbl->Release(device);
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &kept) == D3D_OK);
    EXPECT(before->lpVtbl->AddRef(before) == chain_refs + 1);
    before->lpVtbl->Release(before);
    EXPECT(device->lpVtbl->AddRef(device) == device_refs + 2);
    device->lpVtbl->Release(device);
    EXPECT(kept->lpVtbl->Release(kept) == 0);
    EXPECT(kept->lpVtbl->Release(kept) == 0);
    EXPECT(kept->lpVtbl->AddRef(kept) == 1);
    parameters = parameters_for(window, 12, TRUE);
    EXPECT(device->lpVtbl->Reset(device, &parameters) == D3D_OK);
    EXPECT(device->lpVtbl->GetSwapChain(device, 0, &after) == D3D_OK && after == before);
    after->lpVtbl->Release(after);
    EXPECT(kept->lpVtbl->GetDesc(kept, &desc) == D3D_OK && desc.Width == 16);
    // Detached: its container is the device, not the swap chain.
    void *container = NULL;
    EXPECT(kept->lpVtbl->GetContainer(kept, &IID_IDirect3DSwapChain9, &container) == E_NOINTERFACE);
    EXPECT(kept->lpVtbl->GetContainer(kept, &IID_IDirect3DDevice9, &container) == D3D_OK && container == device);
    device->lpVtbl->Release(device);
    kept->lpVtbl->Release(kept);
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(back->lpVtbl->GetDesc(back, &desc) == D3D_OK && desc.Width == 12);
    back->lpVtbl->Release(back);
    // An additional swap chain on another window: rendered into and presented through its own Present, not listed by
    // the device, and blocking Reset while held.
    {
        void *other_layer = layer_metal(8, 8);
        HWND other = NULL;
        EXPECT(tezhip_d3d9_window_from_layer(other_layer, &other) == S_OK);
        D3DPRESENT_PARAMETERS extra = parameters_for(other, 8, FALSE);
        IDirect3DSwapChain9 *chain = NULL;
        EXPECT(device->lpVtbl->CreateAdditionalSwapChain(device, &extra, &chain) == D3D_OK);
        EXPECT(device->lpVtbl->GetNumberOfSwapChains(device) == 1);
        IDirect3DSurface9 *extra_back = NULL, *main_back = NULL;
        EXPECT(chain->lpVtbl->GetBackBuffer(chain, 0, D3DBACKBUFFER_TYPE_MONO, &extra_back) == D3D_OK);
        // A refusal leaves the output as it was; fullscreen additional swap chains are refused.
        IDirect3DSurface9 *untouched = (IDirect3DSurface9 *)(uintptr_t)0xdeadbeef;
        EXPECT(chain->lpVtbl->GetBackBuffer(chain, 1, D3DBACKBUFFER_TYPE_MONO, &untouched) == D3DERR_INVALIDCALL &&
            untouched == (IDirect3DSurface9 *)(uintptr_t)0xdeadbeef);
        IDirect3DSwapChain9 *fullscreen = NULL;
        D3DPRESENT_PARAMETERS whole = extra;
        whole.Windowed = FALSE;
        EXPECT(device->lpVtbl->CreateAdditionalSwapChain(device, &whole, &fullscreen) == D3DERR_INVALIDCALL && fullscreen == NULL);
        // The type is ignored.
        IDirect3DSurface9 *same = NULL;
        EXPECT(chain->lpVtbl->GetBackBuffer(chain, 0, (D3DBACKBUFFER_TYPE)0xdeadbeef, &same) == D3D_OK && same == extra_back);
        same->lpVtbl->Release(same);
        EXPECT(extra_back->lpVtbl->GetDesc(extra_back, &desc) == D3D_OK && desc.Width == 8);
        EXPECT(device->lpVtbl->GetRenderTarget(device, 0, &main_back) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderTarget(device, 0, extra_back) == D3D_OK);
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff00ff00, 1, 0) == D3D_OK);
        EXPECT(chain->lpVtbl->Present(chain, NULL, NULL, NULL, NULL, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderTarget(device, 0, main_back) == D3D_OK);
        main_back->lpVtbl->Release(main_back);
        extra_back->lpVtbl->Release(extra_back);
        parameters = parameters_for(window, 16, TRUE);
        EXPECT(device->lpVtbl->Reset(device, &parameters) == D3DERR_INVALIDCALL);
        EXPECT(chain->lpVtbl->Release(chain) == 0);
        EXPECT(device->lpVtbl->Reset(device, &parameters) == D3D_OK);
        tezhip_d3d9_window_release(other);
        layer_release(other_layer);
    }
    // Without the automatic depth-stencil surface: none bound.
    parameters = parameters_for(window, 16, FALSE);
    EXPECT(device->lpVtbl->Reset(device, &parameters) == D3D_OK);
    depth = (IDirect3DSurface9 *)(uintptr_t)1;
    EXPECT(device->lpVtbl->GetDepthStencilSurface(device, &depth) == D3DERR_NOTFOUND && depth == NULL);
    managed->lpVtbl->Release(managed);
    EXPECT(device->lpVtbl->Release(device) == 0);

    // A device with no window at all is made: it draws and reads back, and Present presents nothing.
    {
        IDirect3DDevice9 *windowless = NULL;
        IDirect3DSurface9 *back_buffer = NULL, *copy = NULL;
        D3DPRESENT_PARAMETERS none = parameters_for(NULL, 8, FALSE);
        D3DLOCKED_RECT read;
        EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, NULL, D3DCREATE_HARDWARE_VERTEXPROCESSING, &none, &windowless) == D3D_OK);
        EXPECT(windowless->lpVtbl->Clear(windowless, 0, NULL, D3DCLEAR_TARGET, 0xffff0000, 1.0f, 0) == D3D_OK);
        EXPECT(windowless->lpVtbl->GetBackBuffer(windowless, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back_buffer) == D3D_OK);
        EXPECT(windowless->lpVtbl->CreateOffscreenPlainSurface(windowless, 8, 8, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
        EXPECT(windowless->lpVtbl->GetRenderTargetData(windowless, back_buffer, copy) == D3D_OK);
        EXPECT(copy->lpVtbl->LockRect(copy, &read, NULL, D3DLOCK_READONLY) == D3D_OK && (*(DWORD *)read.pBits & 0xffffff) == 0xff0000);
        EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
        EXPECT(windowless->lpVtbl->Present(windowless, NULL, NULL, NULL, NULL) == D3D_OK);
        copy->lpVtbl->Release(copy);
        back_buffer->lpVtbl->Release(back_buffer);
        EXPECT(windowless->lpVtbl->Release(windowless) == 0);
    }
    // Present moves the back buffers' contents a place (Windows' flip chain, DISCARD too): buffer 0 takes buffer 1's,
    // 1 takes 2's, 2 the shown 0's; the bound render target stays the same surface.
    {
        IDirect3DDevice9 *flipping = NULL;
        IDirect3DSurface9 *buffers[3] = {NULL, NULL, NULL}, *copy = NULL, *bound = NULL;
        D3DPRESENT_PARAMETERS flip = parameters_for(window, 8, FALSE);
        flip.BackBufferCount = 3;
        EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &flip, &flipping) == D3D_OK);
        const D3DCOLOR fills[3] = {0xffff0000, 0xff00ff00, 0xff0000ff};
        for (int k = 0; k < 3; k++) {
            EXPECT(flipping->lpVtbl->GetBackBuffer(flipping, 0, k, D3DBACKBUFFER_TYPE_MONO, &buffers[k]) == D3D_OK);
            EXPECT(flipping->lpVtbl->ColorFill(flipping, buffers[k], NULL, fills[k]) == D3D_OK);
        }
        EXPECT(flipping->lpVtbl->SetRenderTarget(flipping, 0, buffers[2]) == D3D_OK);
        EXPECT(flipping->lpVtbl->Present(flipping, NULL, NULL, NULL, NULL) == D3D_OK);
        EXPECT(flipping->lpVtbl->GetRenderTarget(flipping, 0, &bound) == D3D_OK && bound == buffers[2]);
        bound->lpVtbl->Release(bound);
        // GetFrontBufferData reads the image shown (buffer 0's red), into an A8R8G8B8 SYSTEMMEM surface's top left,
        // alpha 1; another format is refused.
        {
            IDirect3DSurface9 *front = NULL, *wrong = NULL;
            D3DLOCKED_RECT read;
            EXPECT(flipping->lpVtbl->CreateOffscreenPlainSurface(flipping, 16, 16, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &front, NULL) == D3D_OK);
            EXPECT(flipping->lpVtbl->GetFrontBufferData(flipping, 0, front) == D3D_OK);
            EXPECT(front->lpVtbl->LockRect(front, &read, NULL, D3DLOCK_READONLY) == D3D_OK);
            EXPECT(((DWORD *)((uint8_t *)read.pBits + 7 * read.Pitch))[7] == 0xffff0000);
            EXPECT(front->lpVtbl->UnlockRect(front) == D3D_OK);
            EXPECT(flipping->lpVtbl->CreateOffscreenPlainSurface(flipping, 16, 16, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &wrong, NULL) == D3D_OK);
            EXPECT(flipping->lpVtbl->GetFrontBufferData(flipping, 0, wrong) == D3DERR_INVALIDCALL);
            EXPECT(flipping->lpVtbl->GetFrontBufferData(flipping, 1, front) == D3DERR_INVALIDCALL);
            wrong->lpVtbl->Release(wrong);
            front->lpVtbl->Release(front);
            // GetRasterStatus answers a scanline within the frame (READ_SCANLINE in the caps; without a display, as on
            // macOS here, the swap chain's 8 rows).
            D3DRASTER_STATUS raster;
            D3DCAPS9 caps;
            EXPECT(flipping->lpVtbl->GetDeviceCaps(flipping, &caps) == D3D_OK && (caps.Caps & D3DCAPS_READ_SCANLINE));
            EXPECT(flipping->lpVtbl->GetRasterStatus(flipping, 0, &raster) == D3D_OK);
#ifndef _WIN32
            EXPECT(raster.ScanLine < 8);
#endif
            EXPECT(!raster.InVBlank || raster.ScanLine == 0);
        }
        EXPECT(flipping->lpVtbl->CreateOffscreenPlainSurface(flipping, 8, 8, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
        const DWORD expected[3] = {0x00ff00, 0x0000ff, 0xff0000};
        for (int k = 0; k < 3; k++) {
            D3DLOCKED_RECT read;
            EXPECT(flipping->lpVtbl->GetRenderTargetData(flipping, buffers[k], copy) == D3D_OK);
            EXPECT(copy->lpVtbl->LockRect(copy, &read, NULL, D3DLOCK_READONLY) == D3D_OK);
            EXPECT((*(DWORD *)read.pBits & 0xffffff) == expected[k]);
            EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
        }
        // A Clear after it reaches the bound surface's new contents (the old buffer 0's).
        EXPECT(flipping->lpVtbl->Clear(flipping, 0, NULL, D3DCLEAR_TARGET, 0xff808080, 0.0f, 0) == D3D_OK);
        EXPECT(flipping->lpVtbl->Present(flipping, NULL, NULL, NULL, NULL) == D3D_OK);
        {
            D3DLOCKED_RECT read;
            EXPECT(flipping->lpVtbl->GetRenderTargetData(flipping, buffers[1], copy) == D3D_OK);
            EXPECT(copy->lpVtbl->LockRect(copy, &read, NULL, D3DLOCK_READONLY) == D3D_OK);
            EXPECT((*(DWORD *)read.pBits & 0xffffff) == 0x808080);
            EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
        }
        copy->lpVtbl->Release(copy);
        for (int k = 0; k < 3; k++) buffers[k]->lpVtbl->Release(buffers[k]);
        EXPECT(flipping->lpVtbl->Release(flipping) == 0);
    }
    // Present's rectangles: the back buffer's source rectangle stretched into the destination rectangle of the window's
    // client area (16x16 here), the rest of the window keeping what earlier presents put there (black before any);
    // a destination past the window's edge is clipped, with the source in proportion. GetFrontBufferData reads it.
    {
        IDirect3DDevice9 *presenting = NULL;
        IDirect3DSurface9 *front = NULL;
        D3DPRESENT_PARAMETERS rects = parameters_for(window, 16, FALSE);
        EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &rects, &presenting) == D3D_OK);
        const RECT top_left = {0, 0, 8, 8}, top_right = {8, 0, 16, 8}, bottom_left = {0, 8, 8, 16}, over_edge = {12, 12, 20, 20};
        const RECT left_half = {0, 0, 8, 16}, right_half = {8, 0, 16, 16};
        EXPECT(presenting->lpVtbl->Clear(presenting, 0, NULL, D3DCLEAR_TARGET, 0xffff0000, 1, 0) == D3D_OK);
        EXPECT(presenting->lpVtbl->Present(presenting, NULL, &top_left, NULL, NULL) == D3D_OK);
        EXPECT(presenting->lpVtbl->Clear(presenting, 0, NULL, D3DCLEAR_TARGET, 0xff00ff00, 1, 0) == D3D_OK);
        EXPECT(presenting->lpVtbl->Present(presenting, NULL, &top_right, NULL, NULL) == D3D_OK);
        // The back buffer's left half blue, its right half yellow: the right half into the bottom left quarter, then the
        // whole into 8x8 at (12, 12), of which the window shows the 4x4 from the blue half.
        EXPECT(presenting->lpVtbl->Clear(presenting, 1, (const D3DRECT *)&left_half, D3DCLEAR_TARGET, 0xff0000ff, 1, 0) == D3D_OK);
        EXPECT(presenting->lpVtbl->Clear(presenting, 1, (const D3DRECT *)&right_half, D3DCLEAR_TARGET, 0xffffff00, 1, 0) == D3D_OK);
        EXPECT(presenting->lpVtbl->Present(presenting, &right_half, &bottom_left, NULL, NULL) == D3D_OK);
        EXPECT(presenting->lpVtbl->Clear(presenting, 1, (const D3DRECT *)&left_half, D3DCLEAR_TARGET, 0xff0000ff, 1, 0) == D3D_OK);
        EXPECT(presenting->lpVtbl->Clear(presenting, 1, (const D3DRECT *)&right_half, D3DCLEAR_TARGET, 0xffffff00, 1, 0) == D3D_OK);
        EXPECT(presenting->lpVtbl->Present(presenting, NULL, &over_edge, NULL, NULL) == D3D_OK);
        EXPECT(presenting->lpVtbl->CreateOffscreenPlainSurface(presenting, 16, 16, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &front, NULL) == D3D_OK);
        EXPECT(presenting->lpVtbl->GetFrontBufferData(presenting, 0, front) == D3D_OK);
        D3DLOCKED_RECT read;
        EXPECT(front->lpVtbl->LockRect(front, &read, NULL, D3DLOCK_READONLY) == D3D_OK);
        const struct { int x, y; DWORD color; } shown[] = {{3, 3, 0xffff0000}, {12, 3, 0xff00ff00}, {3, 12, 0xffffff00}, {14, 14, 0xff0000ff},
            {10, 10, 0xff000000}, {14, 10, 0xff000000}};
        for (size_t k = 0; k < sizeof shown / sizeof shown[0]; k++) {
            const DWORD got = ((DWORD *)((uint8_t *)read.pBits + shown[k].y * read.Pitch))[shown[k].x];
            if (got != shown[k].color) fprintf(stderr, "front (%d, %d): %08x, expected %08x\n", shown[k].x, shown[k].y, got, shown[k].color);
            EXPECT(got == shown[k].color);
        }
        EXPECT(front->lpVtbl->UnlockRect(front) == D3D_OK);
        front->lpVtbl->Release(front);
        EXPECT(presenting->lpVtbl->Release(presenting) == 0);
    }
    // ResetEx is not refused while DEFAULT resources are held.
    IDirect3D9Ex *d3d_ex = NULL;
    EXPECT(Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d_ex) == D3D_OK);
    parameters = parameters_for(window, 8, TRUE);
    IDirect3DDevice9Ex *device_ex = NULL;
    EXPECT(d3d_ex->lpVtbl->CreateDeviceEx(d3d_ex, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, NULL, &device_ex) == D3D_OK);
    EXPECT(device_ex->lpVtbl->CreateRenderTarget(device_ex, 8, 8, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL) == D3D_OK);
    // State survives a 9Ex device's Reset (D3D9Ex loses nothing): LIGHTING stays off, and the draw at the new size
    // is unlit green.
    EXPECT(device_ex->lpVtbl->SetRenderState(device_ex, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device_ex->lpVtbl->SetRenderState(device_ex, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    // Render targets 1 to 3 are unbound by it all the same.
    EXPECT(device_ex->lpVtbl->SetRenderTarget(device_ex, 1, target) == D3D_OK);
    parameters = parameters_for(window, 16, TRUE);
    EXPECT(device_ex->lpVtbl->ResetEx(device_ex, &parameters, NULL) == D3D_OK);
    {
        IDirect3DSurface9 *second_target = (IDirect3DSurface9 *)(uintptr_t)1;
        EXPECT(device_ex->lpVtbl->GetRenderTarget(device_ex, 1, &second_target) == D3DERR_NOTFOUND);
    }
    EXPECT(device_ex->lpVtbl->GetRenderState(device_ex, D3DRS_LIGHTING, &value) == D3D_OK && value == FALSE);
    if (draw_and_read((IDirect3DDevice9 *)device_ex, 16, 15, 15, &pixel)) return 1;
    EXPECT(pixel == 0x00ff00);
    target->lpVtbl->Release(target);
    // 9Ex takes up to 30 back buffers with any swap effect.
    parameters = parameters_for(window, 8, TRUE);
    parameters.BackBufferCount = 30;
    EXPECT(device_ex->lpVtbl->ResetEx(device_ex, &parameters, NULL) == D3D_OK);
    IDirect3DSurface9 *last = NULL;
    EXPECT(device_ex->lpVtbl->GetBackBuffer(device_ex, 0, 29, D3DBACKBUFFER_TYPE_MONO, &last) == D3D_OK);
    last->lpVtbl->Release(last);
    parameters.BackBufferCount = 31;
    EXPECT(device_ex->lpVtbl->ResetEx(device_ex, &parameters, NULL) == D3DERR_INVALIDCALL);
    // Frame latency from 1 to 30 (0 the default); CreateDepthStencilSurfaceEx's usage adds to DEPTHSTENCIL.
    EXPECT(device_ex->lpVtbl->SetMaximumFrameLatency(device_ex, 30) == D3D_OK);
    EXPECT(device_ex->lpVtbl->SetMaximumFrameLatency(device_ex, 31) == D3DERR_INVALIDCALL);
    IDirect3DSurface9 *restricted = (IDirect3DSurface9 *)(uintptr_t)0xdeadbeef;
    EXPECT(device_ex->lpVtbl->CreateDepthStencilSurfaceEx(device_ex, 8, 8, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &restricted, NULL,
        D3DUSAGE_DEPTHSTENCIL) == D3DERR_INVALIDCALL && restricted == (IDirect3DSurface9 *)(uintptr_t)0xdeadbeef);
    EXPECT(device_ex->lpVtbl->CreateDepthStencilSurfaceEx(device_ex, 8, 8, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &restricted, NULL,
        D3DUSAGE_RESTRICTED_CONTENT) == D3D_OK);
    EXPECT(restricted->lpVtbl->GetDesc(restricted, &desc) == D3D_OK && desc.Usage == (D3DUSAGE_DEPTHSTENCIL | D3DUSAGE_RESTRICTED_CONTENT));
    restricted->lpVtbl->Release(restricted);
    // The 9Ex surface creators take the content restrictions alone: DYNAMIC or RENDERTARGET usages are refused.
    restricted = (IDirect3DSurface9 *)(uintptr_t)0xdeadbeef;
    EXPECT(device_ex->lpVtbl->CreateDepthStencilSurfaceEx(device_ex, 8, 8, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &restricted, NULL,
        D3DUSAGE_DYNAMIC) == D3DERR_INVALIDCALL);
    EXPECT(device_ex->lpVtbl->CreateRenderTargetEx(device_ex, 8, 8, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &restricted, NULL,
        D3DUSAGE_RENDERTARGET) == D3DERR_INVALIDCALL);
    EXPECT(device_ex->lpVtbl->CreateOffscreenPlainSurfaceEx(device_ex, 8, 8, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &restricted, NULL,
        D3DUSAGE_DYNAMIC) == D3DERR_INVALIDCALL && restricted == NULL);
    EXPECT(device_ex->lpVtbl->CreateRenderTargetEx(device_ex, 8, 8, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &restricted, NULL, 0) == D3D_OK);
    // 9Ex SYSTEMMEM textures (2D, one level) and plain surfaces may live in the program's memory, rows unpadded; buffers
    // may not. GetRenderTargetData fills such a surface.
    {
        static uint32_t memory[8 * 8];
        void *mem = memory;
        IDirect3DTexture9 *user_texture = NULL;
        IDirect3DVertexBuffer9 *user_buffer = NULL;
        IDirect3DSurface9 *user_surface = NULL;
        D3DLOCKED_RECT user_lock;
        EXPECT(device_ex->lpVtbl->CreateTexture(device_ex, 8, 8, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &user_texture, &mem) == D3DERR_INVALIDCALL);
        EXPECT(device_ex->lpVtbl->CreateTexture(device_ex, 7, 7, 1, 0, D3DFMT_L8, D3DPOOL_SYSTEMMEM, &user_texture, &mem) == D3D_OK);
        EXPECT(user_texture->lpVtbl->LockRect(user_texture, 0, &user_lock, NULL, 0) == D3D_OK && user_lock.pBits == mem && user_lock.Pitch == 7);
        EXPECT(user_texture->lpVtbl->UnlockRect(user_texture, 0) == D3D_OK);
        user_texture->lpVtbl->Release(user_texture);
        EXPECT(device_ex->lpVtbl->CreateVertexBuffer(device_ex, 16, 0, 0, D3DPOOL_SYSTEMMEM, &user_buffer, &mem) == D3DERR_NOTAVAILABLE);
        EXPECT(device_ex->lpVtbl->CreateOffscreenPlainSurface(device_ex, 8, 8, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &user_surface, &mem) == D3D_OK);
        EXPECT(device_ex->lpVtbl->ColorFill(device_ex, restricted, NULL, 0xff00ff00) == D3D_OK);
        EXPECT(device_ex->lpVtbl->GetRenderTargetData(device_ex, restricted, user_surface) == D3D_OK);
        EXPECT((memory[0] & 0xffffff) == 0x00ff00 && (memory[63] & 0xffffff) == 0x00ff00);
        user_surface->lpVtbl->Release(user_surface);
        // A 9Ex device's available texture memory is not lowered by its textures (virtualized).
        UINT before = device_ex->lpVtbl->GetAvailableTextureMem(device_ex);
        IDirect3DTexture9 *big = NULL;
        EXPECT(device_ex->lpVtbl->CreateTexture(device_ex, 1024, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &big, NULL) == D3D_OK);
        EXPECT(device_ex->lpVtbl->GetAvailableTextureMem(device_ex) == before);
        big->lpVtbl->Release(big);
    }
    restricted->lpVtbl->Release(restricted);
    EXPECT(device_ex->lpVtbl->Release(device_ex) == 0);
    // IDirect3D9Ex's CreateDevice makes a 9Ex device.
    IDirect3DDevice9 *plain = NULL;
    parameters = parameters_for(window, 8, FALSE);
    EXPECT(d3d_ex->lpVtbl->CreateDevice(d3d_ex, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &plain) == D3D_OK);
    EXPECT(plain->lpVtbl->QueryInterface(plain, &IID_IDirect3DDevice9Ex, (void **)&device_ex) == D3D_OK && device_ex != NULL);
    device_ex->lpVtbl->Release(device_ex);
    EXPECT(plain->lpVtbl->Release(plain) == 0);
    d3d_ex->lpVtbl->Release(d3d_ex);

    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 Reset: ok\n");
    return 0;
}
