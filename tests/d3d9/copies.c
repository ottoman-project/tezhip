// Tezhip's Direct3D 9 copies and texture kinds: StretchRect (exact, scaled and filtered,
// depth-stencil surfaces whole), ColorFill (whole and rectangles), UpdateSurface and UpdateTexture from system
// memory, a DYNAMIC texture's level relocked after a GPU write, cube textures' faces and volume textures' volumes
// locked and sampled through fixed function, and the material and light calls' storage.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 8

static int near(uint32_t got, uint32_t want) {
    for (int shift = 0; shift < 24; shift += 8) {
        int a = (int)((got >> shift) & 0xff), b = (int)((want >> shift) & 0xff);
        if (a - b > 2 || b - a > 2) return 0;
    }
    return 1;
}

// `surface`'s pixels (a GPU X8R8G8B8 or A8R8G8B8 surface of SIZE x SIZE) as 0x00RRGGBB.
static int read_surface(IDirect3DDevice9 *device, IDirect3DSurface9 *surface, uint32_t *pixels) {
    D3DSURFACE_DESC desc;
    EXPECT(surface->lpVtbl->GetDesc(surface, &desc) == D3D_OK);
    IDirect3DSurface9 *copy = NULL;
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, surface, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    for (UINT y = 0; y < desc.Height; y++)
        for (UINT x = 0; x < desc.Width; x++)
            pixels[y * desc.Width + x] = ((const uint32_t *)((const uint8_t *)locked.pBits + y * locked.Pitch))[x] & 0x00ffffffu;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    return 0;
}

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

struct tl_vertex { float x, y, z, rhw; float u, v, w; };

// A pre-transformed quad over the target with one 3D texture coordinate at every corner.
static int draw_quad(IDirect3DDevice9 *device, float u, float v, float w) {
    const struct tl_vertex q[4] = {{-0.5f, -0.5f, 0.5f, 1, u, v, w}, {SIZE - 0.5f, -0.5f, 0.5f, 1, u, v, w},
        {-0.5f, SIZE - 0.5f, 0.5f, 1, u, v, w}, {SIZE - 0.5f, SIZE - 0.5f, 0.5f, 1, u, v, w}};
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]) == D3D_OK);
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
    parameters.EnableAutoDepthStencil = TRUE;
    parameters.AutoDepthStencilFormat = D3DFMT_D24S8;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, flags, &parameters, &device) == D3D_OK);
    uint32_t pixels[SIZE * SIZE];
    IDirect3DSurface9 *back = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);

    // ColorFill: a whole offscreen plain surface, then a rectangle of it.
    IDirect3DSurface9 *plain = NULL;
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &plain, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->ColorFill(device, plain, NULL, 0xff0000ff) == D3D_OK);
    RECT fill = {2, 1, 6, 3};
    EXPECT(device->lpVtbl->ColorFill(device, plain, &fill, 0xffffff00) == D3D_OK);
    if (read_surface(device, plain, pixels)) return 1;
    EXPECT_RECT(pixels, 2, 1, 6, 3, 0xffff00, 0x0000ff);
    RECT outside = {4, 4, 9, 6};
    EXPECT(device->lpVtbl->ColorFill(device, plain, &outside, 0) == D3DERR_INVALIDCALL);
    // A texture's level takes fills only when the texture renders; block formats take whole blocks.
    {
        IDirect3DTexture9 *plain_texture = NULL, *rendered = NULL;
        IDirect3DSurface9 *level = NULL, *blocks = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &plain_texture, NULL) == D3D_OK);
        EXPECT(plain_texture->lpVtbl->GetSurfaceLevel(plain_texture, 0, &level) == D3D_OK);
        EXPECT(device->lpVtbl->ColorFill(device, level, NULL, 0xff00ff00) == D3DERR_INVALIDCALL);
        level->lpVtbl->Release(level);
        plain_texture->lpVtbl->Release(plain_texture);
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rendered, NULL) == D3D_OK);
        EXPECT(rendered->lpVtbl->GetSurfaceLevel(rendered, 0, &level) == D3D_OK);
        EXPECT(device->lpVtbl->ColorFill(device, level, NULL, 0xff00ff00) == D3D_OK);
        level->lpVtbl->Release(level);
        rendered->lpVtbl->Release(rendered);
        EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, 16, 16, D3DFMT_DXT1, D3DPOOL_DEFAULT, &blocks, NULL) == D3D_OK);
        RECT aligned = {4, 4, 8, 8}, misaligned = {5, 5, 7, 7};
        EXPECT(device->lpVtbl->ColorFill(device, blocks, NULL, 0xffff0000) == D3D_OK);
        EXPECT(device->lpVtbl->ColorFill(device, blocks, &aligned, 0xff00ff00) == D3D_OK);
        EXPECT(device->lpVtbl->ColorFill(device, blocks, &misaligned, 0xff0000ff) == D3DERR_INVALIDCALL);
        blocks->lpVtbl->Release(blocks);
    }

    // CheckDeviceFormatConversion: a format to itself (any), between unsigned normalized RGB formats into one that
    // renders, not into luminance or between floats; and StretchRect converting R5G6B5 into the X8R8G8B8 back buffer.
    EXPECT(d3d->lpVtbl->CheckDeviceFormatConversion(d3d, 0, D3DDEVTYPE_HAL, (D3DFORMAT)200, (D3DFORMAT)200) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceFormatConversion(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceFormatConversion(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_R5G6B5, D3DFMT_X8R8G8B8) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceFormatConversion(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_L8) == D3DERR_NOTAVAILABLE);
    EXPECT(d3d->lpVtbl->CheckDeviceFormatConversion(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_R32F, D3DFMT_R16F) == D3DERR_NOTAVAILABLE);
    {
        IDirect3DSurface9 *wide = NULL;
        EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_R5G6B5, D3DPOOL_DEFAULT, &wide, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->ColorFill(device, wide, NULL, 0xffff0000) == D3D_OK);
        EXPECT(device->lpVtbl->StretchRect(device, wide, NULL, back, NULL, D3DTEXF_NONE) == D3D_OK);
        if (read_surface(device, back, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xff0000, 0xff0000);
        wide->lpVtbl->Release(wide);
    }

    // StretchRect: the plain surface copied exactly into the back buffer, then its yellow rectangle stretched
    // over the whole back buffer, then the left half scaled into the right with a filter.
    EXPECT(device->lpVtbl->StretchRect(device, plain, NULL, back, NULL, D3DTEXF_NONE) == D3D_OK);
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 2, 1, 6, 3, 0xffff00, 0x0000ff);
    EXPECT(device->lpVtbl->StretchRect(device, plain, &fill, back, NULL, D3DTEXF_POINT) == D3D_OK);
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffff00, 0);
    EXPECT(device->lpVtbl->StretchRect(device, back, NULL, back, NULL, D3DTEXF_NONE) == D3DERR_INVALIDCALL);
    // From a DEFAULT texture's level (DevCaps2 says so), never from a MANAGED one's.
    {
        D3DCAPS9 caps;
        EXPECT(device->lpVtbl->GetDeviceCaps(device, &caps) == D3D_OK && (caps.DevCaps2 & D3DDEVCAPS2_CAN_STRETCHRECT_FROM_TEXTURES));
        IDirect3DTexture9 *gpu_texture = NULL, *managed_texture = NULL;
        IDirect3DSurface9 *gpu_level = NULL, *managed_level = NULL, *small_target = NULL;
        EXPECT(device->lpVtbl->CreateRenderTarget(device, 8, 8, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &small_target, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &gpu_texture, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &managed_texture, NULL) == D3D_OK);
        EXPECT(gpu_texture->lpVtbl->GetSurfaceLevel(gpu_texture, 0, &gpu_level) == D3D_OK);
        EXPECT(managed_texture->lpVtbl->GetSurfaceLevel(managed_texture, 0, &managed_level) == D3D_OK);
        EXPECT(device->lpVtbl->StretchRect(device, gpu_level, NULL, small_target, NULL, D3DTEXF_NONE) == D3D_OK);
        EXPECT(device->lpVtbl->StretchRect(device, managed_level, NULL, small_target, NULL, D3DTEXF_NONE) == D3DERR_INVALIDCALL);
        small_target->lpVtbl->Release(small_target);
        gpu_level->lpVtbl->Release(gpu_level);
        managed_level->lpVtbl->Release(managed_level);
        gpu_texture->lpVtbl->Release(gpu_texture);
        managed_texture->lpVtbl->Release(managed_texture);
    }
    EXPECT(device->lpVtbl->ColorFill(device, plain, NULL, 0xff00ff00) == D3D_OK);
    RECT left = {0, 0, SIZE / 2, SIZE}, right = {SIZE / 2, 0, SIZE, SIZE};
    EXPECT(device->lpVtbl->StretchRect(device, plain, &left, back, &right, D3DTEXF_LINEAR) == D3D_OK);
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, SIZE / 2, 0, SIZE, SIZE, 0x00ff00, 0xffff00);
    // A depth-stencil surface copies whole into another of its size and format, not part of it.
    IDirect3DSurface9 *depth = NULL, *depth2 = NULL;
    EXPECT(device->lpVtbl->GetDepthStencilSurface(device, &depth) == D3D_OK);
    EXPECT(device->lpVtbl->CreateDepthStencilSurface(device, SIZE, SIZE, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &depth2, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->StretchRect(device, depth, NULL, depth2, NULL, D3DTEXF_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->StretchRect(device, depth, &left, depth2, &left, D3DTEXF_NONE) == D3DERR_INVALIDCALL);
    {
        // Rectangles covering the whole surfaces are whole copies.
        D3DSURFACE_DESC d;
        EXPECT(depth->lpVtbl->GetDesc(depth, &d) == D3D_OK);
        RECT all = {0, 0, (LONG)d.Width, (LONG)d.Height};
        EXPECT(device->lpVtbl->StretchRect(device, depth, &all, depth2, &all, D3DTEXF_NONE) == D3D_OK);
    }
    depth2->lpVtbl->Release(depth2);
    depth->lpVtbl->Release(depth);

    // UpdateSurface: a system-memory surface's rectangle into the back buffer at a point.
    IDirect3DSurface9 *system = NULL;
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &system, NULL) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(system->lpVtbl->LockRect(system, &locked, NULL, 0) == D3D_OK);
    for (int y = 0; y < SIZE; y++)
        for (int x = 0; x < SIZE; x++) ((uint32_t *)((uint8_t *)locked.pBits + y * locked.Pitch))[x] = 0xffff00ff;
    EXPECT(system->lpVtbl->UnlockRect(system) == D3D_OK);
    RECT part = {0, 0, 2, 2};
    POINT at = {5, 6};
    EXPECT(device->lpVtbl->UpdateSurface(device, system, &part, back, &at) == D3D_OK);
    // The source can be written again at once: the copy was staged.
    EXPECT(system->lpVtbl->LockRect(system, &locked, NULL, 0) == D3D_OK);
    memset(locked.pBits, 0, (size_t)locked.Pitch * SIZE);
    EXPECT(system->lpVtbl->UnlockRect(system) == D3D_OK);
    if (read_surface(device, back, pixels)) return 1;
    EXPECT(near(pixels[6 * SIZE + 5], 0xff00ff) && near(pixels[7 * SIZE + 6], 0xff00ff) && near(pixels[5 * SIZE + 5], 0x00ff00));

    // UpdateTexture: a system-memory texture's levels into a DEFAULT texture, read through fixed function.
    IDirect3DTexture9 *staging = NULL, *gpu = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &staging, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &gpu, NULL) == D3D_OK);
    EXPECT(staging->lpVtbl->LockRect(staging, 0, &locked, NULL, 0) == D3D_OK);
    for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) ((uint32_t *)((uint8_t *)locked.pBits + y * locked.Pitch))[x] = 0xff336699;
    EXPECT(staging->lpVtbl->UnlockRect(staging, 0) == D3D_OK);
    EXPECT(device->lpVtbl->UpdateTexture(device, (IDirect3DBaseTexture9 *)staging, (IDirect3DBaseTexture9 *)gpu) == D3D_OK);
    EXPECT(device->lpVtbl->UpdateTexture(device, (IDirect3DBaseTexture9 *)gpu, (IDirect3DBaseTexture9 *)staging) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE3(0)) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)gpu) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    if (draw_quad(device, 0.5f, 0.5f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x336699, 0);
    // Formats differing only in alpha copy as they are, and a source of fewer levels gives the levels it has (Windows'
    // rules); formats needing conversion copy nothing (NVIDIA's behaviour; the call succeeds), and a destination of no
    // source level's size takes the overlap of the source's first levels.
    {
        IDirect3DTexture9 *source = NULL, *opaque = NULL, *narrow = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &source, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 2, 0, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &opaque, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_R5G6B5, D3DPOOL_DEFAULT, &narrow, NULL) == D3D_OK);
        EXPECT(source->lpVtbl->LockRect(source, 0, &locked, NULL, 0) == D3D_OK);
        for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) ((uint32_t *)((uint8_t *)locked.pBits + y * locked.Pitch))[x] = 0xff996633;
        EXPECT(source->lpVtbl->UnlockRect(source, 0) == D3D_OK);
        EXPECT(device->lpVtbl->UpdateTexture(device, (IDirect3DBaseTexture9 *)source, (IDirect3DBaseTexture9 *)narrow) == D3D_OK);
        IDirect3DTexture9 *wider = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &wider, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->UpdateTexture(device, (IDirect3DBaseTexture9 *)source, (IDirect3DBaseTexture9 *)wider) == D3D_OK);
        wider->lpVtbl->Release(wider);
        EXPECT(source->lpVtbl->AddDirtyRect(source, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->UpdateTexture(device, (IDirect3DBaseTexture9 *)source, (IDirect3DBaseTexture9 *)opaque) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)opaque) == D3D_OK);
        if (draw_quad(device, 0.5f, 0.5f, 0)) return 1;
        if (read_surface(device, back, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x996633, 0);
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)gpu) == D3D_OK);
        narrow->lpVtbl->Release(narrow);
        opaque->lpVtbl->Release(opaque);
        source->lpVtbl->Release(source);
    }

    // StretchRect's destinations: a texture that is not a render target takes nothing; an offscreen plain surface
    // takes another's contents unstretched alone.
    IDirect3DSurface9 *gpu_level = NULL, *plain2 = NULL;
    EXPECT(gpu->lpVtbl->GetSurfaceLevel(gpu, 0, &gpu_level) == D3D_OK);
    RECT two_by_two = {0, 0, 2, 2};
    EXPECT(device->lpVtbl->StretchRect(device, back, &two_by_two, gpu_level, NULL, D3DTEXF_NONE) == D3DERR_INVALIDCALL);
    gpu_level->lpVtbl->Release(gpu_level);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &plain2, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->StretchRect(device, plain, NULL, plain2, NULL, D3DTEXF_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->StretchRect(device, plain, &left, plain2, NULL, D3DTEXF_NONE) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->StretchRect(device, back, NULL, plain2, NULL, D3DTEXF_NONE) == D3DERR_INVALIDCALL);
    plain2->lpVtbl->Release(plain2);

    // Dirty regions: the copied source is clean, so a NO_DIRTY_UPDATE write copies nothing; AddDirtyRect of texel
    // (0, 0) copies that texel alone; a READONLY lock marks nothing; a plain lock of texel (1, 1) marks it.
    EXPECT(staging->lpVtbl->LockRect(staging, 0, &locked, NULL, D3DLOCK_NO_DIRTY_UPDATE) == D3D_OK);
    for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) ((uint32_t *)((uint8_t *)locked.pBits + y * locked.Pitch))[x] = 0xff00ff00;
    EXPECT(staging->lpVtbl->UnlockRect(staging, 0) == D3D_OK);
    EXPECT(device->lpVtbl->UpdateTexture(device, (IDirect3DBaseTexture9 *)staging, (IDirect3DBaseTexture9 *)gpu) == D3D_OK);
    if (draw_quad(device, 0.25f, 0.25f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x336699, 0);
    RECT texel = {0, 0, 1, 1}, beyond = {0, 0, 3, 1};
    EXPECT(staging->lpVtbl->AddDirtyRect(staging, &beyond) == D3DERR_INVALIDCALL);
    EXPECT(staging->lpVtbl->AddDirtyRect(staging, &texel) == D3D_OK);
    EXPECT(device->lpVtbl->UpdateTexture(device, (IDirect3DBaseTexture9 *)staging, (IDirect3DBaseTexture9 *)gpu) == D3D_OK);
    if (draw_quad(device, 0.25f, 0.25f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x00ff00, 0);
    if (draw_quad(device, 0.75f, 0.75f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x336699, 0);
    RECT corner = {1, 1, 2, 2};
    EXPECT(staging->lpVtbl->LockRect(staging, 0, &locked, &corner, D3DLOCK_READONLY) == D3D_OK);
    *(uint32_t *)locked.pBits = 0xffff0000;
    EXPECT(staging->lpVtbl->UnlockRect(staging, 0) == D3D_OK);
    EXPECT(device->lpVtbl->UpdateTexture(device, (IDirect3DBaseTexture9 *)staging, (IDirect3DBaseTexture9 *)gpu) == D3D_OK);
    if (draw_quad(device, 0.75f, 0.75f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x336699, 0);
    EXPECT(staging->lpVtbl->LockRect(staging, 0, &locked, &corner, 0) == D3D_OK);
    *(uint32_t *)locked.pBits = 0xff0000ff;
    EXPECT(staging->lpVtbl->UnlockRect(staging, 0) == D3D_OK);
    EXPECT(device->lpVtbl->UpdateTexture(device, (IDirect3DBaseTexture9 *)staging, (IDirect3DBaseTexture9 *)gpu) == D3D_OK);
    if (draw_quad(device, 0.75f, 0.75f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x0000ff, 0);
    // A MANAGED texture starts dirty: what a READONLY lock wrote uploads when it is first set; a NO_DIRTY_UPDATE
    // write does not upload until AddDirtyRect marks it.
    IDirect3DTexture9 *managed = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &managed, NULL) == D3D_OK);
    EXPECT(managed->lpVtbl->LockRect(managed, 0, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) ((uint32_t *)((uint8_t *)locked.pBits + y * locked.Pitch))[x] = 0xffffff00;
    EXPECT(managed->lpVtbl->UnlockRect(managed, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)managed) == D3D_OK);
    if (draw_quad(device, 0.25f, 0.25f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffff00, 0);
    EXPECT(managed->lpVtbl->LockRect(managed, 0, &locked, NULL, D3DLOCK_NO_DIRTY_UPDATE) == D3D_OK);
    for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) ((uint32_t *)((uint8_t *)locked.pBits + y * locked.Pitch))[x] = 0xff00ffff;
    EXPECT(managed->lpVtbl->UnlockRect(managed, 0) == D3D_OK);
    if (draw_quad(device, 0.25f, 0.25f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffff00, 0);
    EXPECT(managed->lpVtbl->AddDirtyRect(managed, NULL) == D3D_OK);
    if (draw_quad(device, 0.25f, 0.25f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x00ffff, 0);
    // EvictManagedResources uploads every MANAGED texture again, the bound one at once.
    EXPECT(managed->lpVtbl->LockRect(managed, 0, &locked, NULL, D3DLOCK_NO_DIRTY_UPDATE) == D3D_OK);
    for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) ((uint32_t *)((uint8_t *)locked.pBits + y * locked.Pitch))[x] = 0xffff00ff;
    EXPECT(managed->lpVtbl->UnlockRect(managed, 0) == D3D_OK);
    EXPECT(device->lpVtbl->EvictManagedResources(device) == D3D_OK);
    if (draw_quad(device, 0.25f, 0.25f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xff00ff, 0);
    // Outside DEFAULT, LockRect takes a rectangle past the level, through the texture and its surface alike, the
    // pointer at the rectangle's top left (Windows' runtime checks none; Windows 7 refused some through surfaces,
    // which Wine's tests call broken); a second lock is refused with the output untouched; unlocking an unlocked level
    // answers D3D_OK through the texture.
    RECT past = {1, 1, 4, 4};
    IDirect3DSurface9 *level0 = NULL;
    D3DLOCKED_RECT whole_lock, kept;
    EXPECT(managed->lpVtbl->GetSurfaceLevel(managed, 0, &level0) == D3D_OK);
    EXPECT(level0->lpVtbl->LockRect(level0, &whole_lock, NULL, 0) == D3D_OK);
    EXPECT(level0->lpVtbl->UnlockRect(level0) == D3D_OK);
    EXPECT(level0->lpVtbl->LockRect(level0, &locked, &past, 0) == D3D_OK);
    EXPECT((uint8_t *)locked.pBits == (uint8_t *)whole_lock.pBits + whole_lock.Pitch + 4);
    kept.pBits = (void *)(uintptr_t)0xdeadbeef;
    kept.Pitch = 1;
    EXPECT(level0->lpVtbl->LockRect(level0, &kept, NULL, 0) == D3DERR_INVALIDCALL && kept.pBits == (void *)(uintptr_t)0xdeadbeef && kept.Pitch == 1);
    EXPECT(level0->lpVtbl->UnlockRect(level0) == D3D_OK);
    EXPECT(level0->lpVtbl->UnlockRect(level0) == D3D_OK);
    level0->lpVtbl->Release(level0);
    EXPECT(managed->lpVtbl->LockRect(managed, 0, &locked, &past, 0) == D3D_OK);
    EXPECT(managed->lpVtbl->UnlockRect(managed, 0) == D3D_OK);
    EXPECT(managed->lpVtbl->UnlockRect(managed, 0) == D3D_OK);
    // DXT1 resources are whole blocks; cube textures take no WRITEONLY.
    {
        IDirect3DTexture9 *odd = NULL;
        IDirect3DCubeTexture9 *written = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_DXT1, D3DPOOL_SYSTEMMEM, &odd, NULL) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 8, 0, 0, D3DFMT_DXT1, D3DPOOL_SYSTEMMEM, &odd, NULL) == D3D_OK);
        odd->lpVtbl->Release(odd);
        EXPECT(device->lpVtbl->CreateCubeTexture(device, 4, 1, D3DUSAGE_WRITEONLY, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &written, NULL) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 1, D3DUSAGE_WRITEONLY, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &odd, NULL) == D3DERR_INVALIDCALL);
        // A MANAGED DXT1 level locks part of a block and unlocks (uploading whole blocks); a volume's box may not.
        IDirect3DTexture9 *blocks = NULL;
        RECT half = {2, 0, 4, 4};
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &blocks, NULL) == D3D_OK);
        EXPECT(blocks->lpVtbl->LockRect(blocks, 0, &locked, &half, 0) == D3D_OK);
        EXPECT(blocks->lpVtbl->UnlockRect(blocks, 0) == D3D_OK);
        blocks->lpVtbl->Release(blocks);
        IDirect3DVolumeTexture9 *volume = NULL;
        D3DLOCKED_BOX box_lock;
        D3DBOX part = {0, 0, 2, 4, 0, 1};
        EXPECT(device->lpVtbl->CreateVolumeTexture(device, 8, 8, 1, 1, 0, D3DFMT_DXT1, D3DPOOL_SYSTEMMEM, &volume, NULL) == D3D_OK);
        EXPECT(volume->lpVtbl->LockBox(volume, 0, &box_lock, &part, 0) == D3DERR_INVALIDCALL);
        volume->lpVtbl->Release(volume);
    }
    // A MANAGED texture's levels follow one another in memory, and every level written through level 0's lock reaches
    // the GPU: level 1 (green) sampled through MAXMIPLEVEL 1.
    {
        IDirect3DTexture9 *chain = NULL;
        D3DLOCKED_RECT first, second;
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 3, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &chain, NULL) == D3D_OK);
        // Private data: D3DERR_NOTFOUND leaves the size as given, and comes before a null size's refusal.
        {
            static const GUID tag = {0x6d1a3c27, 0x1f0e, 0x4b8e, {0x9a, 0x51, 0x2c, 0x7e, 0x10, 0x33, 0x44, 0x55}};
            DWORD stored = 0x12345678, read = 0, size = 0xdeadbabe;
            EXPECT(chain->lpVtbl->GetPrivateData(chain, &tag, &read, &size) == D3DERR_NOTFOUND && size == 0xdeadbabe);
            EXPECT(chain->lpVtbl->GetPrivateData(chain, &tag, NULL, NULL) == D3DERR_NOTFOUND);
            EXPECT(chain->lpVtbl->SetPrivateData(chain, &tag, &stored, sizeof stored, 0) == D3D_OK);
            size = 1;
            EXPECT(chain->lpVtbl->GetPrivateData(chain, &tag, &read, &size) == D3DERR_MOREDATA && size == sizeof stored);
            EXPECT(chain->lpVtbl->GetPrivateData(chain, &tag, &read, &size) == D3D_OK && read == stored);
        }
        EXPECT(chain->lpVtbl->LockRect(chain, 1, &second, NULL, D3DLOCK_READONLY) == D3D_OK);
        EXPECT(chain->lpVtbl->UnlockRect(chain, 1) == D3D_OK);
        // Bound (and so uploaded, zeros) before the write.
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)chain) == D3D_OK);
        EXPECT(chain->lpVtbl->LockRect(chain, 0, &first, NULL, 0) == D3D_OK);
        EXPECT((uint8_t *)second.pBits == (uint8_t *)first.pBits + 4 * first.Pitch);
        uint32_t *texels = (uint32_t *)first.pBits;
        for (int k = 0; k < 16; k++) texels[k] = 0xffff0000;
        for (int k = 16; k < 20; k++) texels[k] = 0xff00ff00;
        texels[20] = 0xff0000ff;
        EXPECT(chain->lpVtbl->UnlockRect(chain, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MIPFILTER, D3DTEXF_POINT) == D3D_OK);
        EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MAXMIPLEVEL, 1) == D3D_OK);
        if (draw_quad(device, 0.5f, 0.5f, 0)) return 1;
        if (read_surface(device, back, pixels)) return 1;
        EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x00ff00, 0);
        EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MAXMIPLEVEL, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
        chain->lpVtbl->Release(chain);
        // A cube texture's faces follow one another, each face's levels (5x5, 2x2, 1x1: 120 bytes) padded to 16.
        IDirect3DCubeTexture9 *cube = NULL;
        D3DLOCKED_RECT face0, face1;
        EXPECT(device->lpVtbl->CreateCubeTexture(device, 5, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &cube, NULL) == D3D_OK);
        EXPECT(cube->lpVtbl->LockRect(cube, D3DCUBEMAP_FACE_POSITIVE_X, 0, &face0, NULL, D3DLOCK_READONLY) == D3D_OK);
        EXPECT(cube->lpVtbl->UnlockRect(cube, D3DCUBEMAP_FACE_POSITIVE_X, 0) == D3D_OK);
        EXPECT(cube->lpVtbl->LockRect(cube, D3DCUBEMAP_FACE_NEGATIVE_X, 0, &face1, NULL, D3DLOCK_READONLY) == D3D_OK);
        EXPECT(cube->lpVtbl->UnlockRect(cube, D3DCUBEMAP_FACE_NEGATIVE_X, 0) == D3D_OK);
        EXPECT((uint8_t *)face1.pBits == (uint8_t *)face0.pBits + 128);
        cube->lpVtbl->Release(cube);
    }
    // ATI1 and ATI2 lock as if a byte a texel: Pitch the width, levels and slices width x height bytes apart, a
    // rectangle's pointer that many texels in. Their blocks still lie in block rows: a MANAGED ATI2 texture written
    // through its lock samples as written: each block's green, then its red, with blue 1.
    {
        const D3DFORMAT ati1 = (D3DFORMAT)MAKEFOURCC('A', 'T', 'I', '1'), ati2 = (D3DFORMAT)MAKEFOURCC('A', 'T', 'I', '2');
        IDirect3DTexture9 *scratch = NULL;
        D3DLOCKED_RECT level0, level1, part;
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 2, 0, ati1, D3DPOOL_SCRATCH, &scratch, NULL) == D3D_OK);
        EXPECT(scratch->lpVtbl->LockRect(scratch, 0, &level0, NULL, D3DLOCK_READONLY) == D3D_OK && level0.Pitch == 8);
        EXPECT(scratch->lpVtbl->UnlockRect(scratch, 0) == D3D_OK);
        EXPECT(scratch->lpVtbl->LockRect(scratch, 1, &level1, NULL, D3DLOCK_READONLY) == D3D_OK && level1.Pitch == 4);
        EXPECT(scratch->lpVtbl->UnlockRect(scratch, 1) == D3D_OK);
        EXPECT((uint8_t *)level1.pBits == (uint8_t *)level0.pBits + 64);
        const RECT corner = {4, 4, 8, 8};
        EXPECT(scratch->lpVtbl->LockRect(scratch, 0, &part, &corner, D3DLOCK_READONLY) == D3D_OK);
        EXPECT(scratch->lpVtbl->UnlockRect(scratch, 0) == D3D_OK);
        EXPECT((uint8_t *)part.pBits == (uint8_t *)level0.pBits + 4 * 8 + 4);
        scratch->lpVtbl->Release(scratch);

        IDirect3DVolumeTexture9 *slices = NULL;
        D3DLOCKED_BOX whole_box, part_box;
        const D3DBOX inner = {4, 0, 8, 4, 1, 2};
        EXPECT(device->lpVtbl->CreateVolumeTexture(device, 8, 4, 2, 1, 0, ati1, D3DPOOL_SCRATCH, &slices, NULL) == D3D_OK);
        EXPECT(slices->lpVtbl->LockBox(slices, 0, &whole_box, NULL, D3DLOCK_READONLY) == D3D_OK);
        EXPECT(whole_box.RowPitch == 8 && whole_box.SlicePitch == 32);
        EXPECT(slices->lpVtbl->UnlockBox(slices, 0) == D3D_OK);
        EXPECT(slices->lpVtbl->LockBox(slices, 0, &part_box, &inner, D3DLOCK_READONLY) == D3D_OK);
        EXPECT(slices->lpVtbl->UnlockBox(slices, 0) == D3D_OK);
        EXPECT((uint8_t *)part_box.pBits == (uint8_t *)whole_box.pBits + 32 + 4);
        slices->lpVtbl->Release(slices);

        IDirect3DTexture9 *normals = NULL;
        D3DLOCKED_RECT blocks;
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 1, 0, ati2, D3DPOOL_MANAGED, &normals, NULL) == D3D_OK);
        EXPECT(normals->lpVtbl->LockRect(normals, 0, &blocks, NULL, 0) == D3D_OK && blocks.Pitch == 8);
        // Four 4x4 blocks in a row, each two single-channel blocks: green with both endpoints 0, red with both 255.
        uint8_t *bytes = blocks.pBits;
        memset(bytes, 0, 64);
        for (int b = 1; b < 8; b += 2) bytes[b * 8] = bytes[b * 8 + 1] = 255;
        EXPECT(normals->lpVtbl->UnlockRect(normals, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)normals) == D3D_OK);
        if (draw_quad(device, 0.75f, 0.75f, 0)) return 1;
        if (read_surface(device, back, pixels)) return 1;
        EXPECT((pixels[0] & 0xffffff) == 0xff00ff && (pixels[SIZE * SIZE - 1] & 0xffffff) == 0xff00ff);
        EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
        normals->lpVtbl->Release(normals);
        // A DEFAULT ATI2 texture's level locks too (read back, written back), as Windows takes it; ATI plain surfaces
        // are SCRATCH ones alone.
        IDirect3DTexture9 *gpu_normals = NULL;
        IDirect3DSurface9 *ati_plain = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 1, 0, ati2, D3DPOOL_DEFAULT, &gpu_normals, NULL) == D3D_OK);
        EXPECT(gpu_normals->lpVtbl->LockRect(gpu_normals, 0, &blocks, NULL, 0) == D3D_OK && blocks.Pitch == 8);
        bytes = blocks.pBits;
        memset(bytes, 0, 64);
        for (int b = 0; b < 8; b++) bytes[b * 8] = bytes[b * 8 + 1] = 255;
        EXPECT(gpu_normals->lpVtbl->UnlockRect(gpu_normals, 0) == D3D_OK);
        EXPECT(gpu_normals->lpVtbl->LockRect(gpu_normals, 0, &blocks, NULL, D3DLOCK_READONLY) == D3D_OK);
        EXPECT(((uint8_t *)blocks.pBits)[0] == 255 && ((uint8_t *)blocks.pBits)[63] == 0);
        EXPECT(gpu_normals->lpVtbl->UnlockRect(gpu_normals, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)gpu_normals) == D3D_OK);
        if (draw_quad(device, 0.75f, 0.75f, 0)) return 1;
        if (read_surface(device, back, pixels)) return 1;
        EXPECT((pixels[0] & 0xffff00) == 0xffff00);
        EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
        gpu_normals->lpVtbl->Release(gpu_normals);
        EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, 8, 8, ati2, D3DPOOL_SYSTEMMEM, &ati_plain, NULL) == D3DERR_INVALIDCALL);
        IDirect3D9 *ati_owner = NULL;
        EXPECT(device->lpVtbl->GetDirect3D(device, &ati_owner) == D3D_OK);
        EXPECT(ati_owner->lpVtbl->CheckDeviceFormat(ati_owner, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_SURFACE, ati2) == D3DERR_NOTAVAILABLE);
        EXPECT(ati_owner->lpVtbl->CheckDeviceFormat(ati_owner, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, ati2) == D3D_OK);
        ati_owner->lpVtbl->Release(ati_owner);
        EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, 8, 8, ati2, D3DPOOL_SCRATCH, &ati_plain, NULL) == D3D_OK);
        ati_plain->lpVtbl->Release(ati_plain);
    }
    // A DEFAULT texture's level that does not lock refuses its unlock too; a depth format's texture without DEPTHSTENCIL
    // is made (sampled alone), as CheckDeviceFormat answers.
    {
        IDirect3DTexture9 *gpu_only = NULL, *depth_only = NULL;
        IDirect3DSurface9 *gpu_level = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &gpu_only, NULL) == D3D_OK);
        EXPECT(gpu_only->lpVtbl->GetSurfaceLevel(gpu_only, 0, &gpu_level) == D3D_OK);
        D3DLOCKED_RECT refused;
        EXPECT(gpu_level->lpVtbl->LockRect(gpu_level, &refused, NULL, 0) == D3DERR_INVALIDCALL);
        EXPECT(gpu_level->lpVtbl->UnlockRect(gpu_level) == D3DERR_INVALIDCALL);
        gpu_level->lpVtbl->Release(gpu_level);
        gpu_only->lpVtbl->Release(gpu_only);
        IDirect3D9 *owner = NULL;
        EXPECT(device->lpVtbl->GetDirect3D(device, &owner) == D3D_OK);
        EXPECT(owner->lpVtbl->CheckDeviceFormat(owner, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_D24S8) == D3D_OK);
        owner->lpVtbl->Release(owner);
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 1, 0, D3DFMT_D24S8, D3DPOOL_DEFAULT, &depth_only, NULL) == D3D_OK);
        depth_only->lpVtbl->Release(depth_only);
    }
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)gpu) == D3D_OK);
    managed->lpVtbl->Release(managed);

    // A DXT1 chain (64 to 1) copied level by level: each level one colour (a block's two endpoints alike). Copies
    // take whole blocks, up to a surface's edge: a 2x2 level into a 4x4 one, or 2x2 of a 4x4 level, is refused.
    IDirect3DTexture9 *dxt_from = NULL, *dxt_to = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 64, 64, 0, 0, D3DFMT_DXT1, D3DPOOL_SYSTEMMEM, &dxt_from, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->CreateTexture(device, 64, 64, 0, 0, D3DFMT_DXT1, D3DPOOL_DEFAULT, &dxt_to, NULL) == D3D_OK);
    EXPECT(dxt_from->lpVtbl->GetLevelCount(dxt_from) == 7);
    const uint16_t level_colors[7] = {0xf800, 0x07e0, 0x001f, 0xffe0, 0xf81f, 0x07ff, 0xffff};
    for (UINT level = 0; level < 7; level++) {
        D3DSURFACE_DESC desc;
        EXPECT(dxt_from->lpVtbl->GetLevelDesc(dxt_from, level, &desc) == D3D_OK);
        EXPECT(dxt_from->lpVtbl->LockRect(dxt_from, level, &locked, NULL, 0) == D3D_OK);
        for (UINT by = 0; by < (desc.Height + 3) / 4; by++)
            for (UINT bx = 0; bx < (desc.Width + 3) / 4; bx++) {
                uint16_t *block = (uint16_t *)((uint8_t *)locked.pBits + by * locked.Pitch + bx * 8);
                block[0] = block[1] = level_colors[level];
                block[2] = block[3] = 0;
            }
        EXPECT(dxt_from->lpVtbl->UnlockRect(dxt_from, level) == D3D_OK);
    }
    IDirect3DSurface9 *dxt_a = NULL, *dxt_b = NULL;
    RECT two = {0, 0, 2, 2};
    EXPECT(dxt_from->lpVtbl->GetSurfaceLevel(dxt_from, 5, &dxt_a) == D3D_OK);
    EXPECT(dxt_to->lpVtbl->GetSurfaceLevel(dxt_to, 4, &dxt_b) == D3D_OK);
    EXPECT(device->lpVtbl->UpdateSurface(device, dxt_a, NULL, dxt_b, NULL) == D3DERR_INVALIDCALL);
    dxt_a->lpVtbl->Release(dxt_a);
    dxt_b->lpVtbl->Release(dxt_b);
    EXPECT(dxt_from->lpVtbl->GetSurfaceLevel(dxt_from, 4, &dxt_a) == D3D_OK);
    EXPECT(dxt_to->lpVtbl->GetSurfaceLevel(dxt_to, 5, &dxt_b) == D3D_OK);
    EXPECT(device->lpVtbl->UpdateSurface(device, dxt_a, &two, dxt_b, NULL) == D3DERR_INVALIDCALL);
    dxt_a->lpVtbl->Release(dxt_a);
    dxt_b->lpVtbl->Release(dxt_b);
    for (UINT level = 0; level < 7; level++) {
        EXPECT(dxt_from->lpVtbl->GetSurfaceLevel(dxt_from, level, &dxt_a) == D3D_OK);
        EXPECT(dxt_to->lpVtbl->GetSurfaceLevel(dxt_to, level, &dxt_b) == D3D_OK);
        EXPECT(device->lpVtbl->UpdateSurface(device, dxt_a, level == 5 ? &two : NULL, dxt_b, NULL) == D3D_OK);
        dxt_a->lpVtbl->Release(dxt_a);
        dxt_b->lpVtbl->Release(dxt_b);
    }
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)dxt_to) == D3D_OK);
    if (draw_quad(device, 0.5f, 0.5f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xff0000, 0);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MAXMIPLEVEL, 6) == D3D_OK);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MIPFILTER, D3DTEXF_POINT) == D3D_OK);
    if (draw_quad(device, 0.5f, 0.5f, 0)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffffff, 0);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MAXMIPLEVEL, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    dxt_from->lpVtbl->Release(dxt_from);
    dxt_to->lpVtbl->Release(dxt_to);

    // A cube texture: each face filled with its own colour; a direction along -y reads face 3 (NEGATIVE_Y).
    IDirect3DCubeTexture9 *cube = NULL;
    EXPECT(device->lpVtbl->CreateCubeTexture(device, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cube, NULL) == D3D_OK);
    const uint32_t face_colors[6] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffff00, 0xffff00ff, 0xff00ffff};
    for (UINT face = 0; face < 6; face++) {
        EXPECT(cube->lpVtbl->LockRect(cube, (D3DCUBEMAP_FACES)face, 0, &locked, NULL, 0) == D3D_OK);
        for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) ((uint32_t *)((uint8_t *)locked.pBits + y * locked.Pitch))[x] = face_colors[face];
        EXPECT(cube->lpVtbl->UnlockRect(cube, (D3DCUBEMAP_FACES)face, 0) == D3D_OK);
    }
    IDirect3DSurface9 *face_surface = NULL;
    EXPECT(cube->lpVtbl->GetCubeMapSurface(cube, D3DCUBEMAP_FACE_NEGATIVE_Z, 0, &face_surface) == D3D_OK);
    face_surface->lpVtbl->Release(face_surface);
    EXPECT(cube->lpVtbl->GetCubeMapSurface(cube, (D3DCUBEMAP_FACES)6, 0, &face_surface) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)cube) == D3D_OK);
    if (draw_quad(device, 0.1f, -1, 0.2f)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xffff00, 0);
    if (draw_quad(device, 1, 0.1f, -0.2f)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xff0000, 0);

    // A volume texture of two slices: the front red, the back green; w 0.75 reads the back.
    IDirect3DVolumeTexture9 *volume = NULL;
    EXPECT(device->lpVtbl->CreateVolumeTexture(device, 2, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &volume, NULL) == D3D_OK);
    D3DLOCKED_BOX box;
    EXPECT(volume->lpVtbl->LockBox(volume, 0, &box, NULL, 0) == D3D_OK);
    for (int z = 0; z < 2; z++)
        for (int y = 0; y < 2; y++)
            for (int x = 0; x < 2; x++)
                ((uint32_t *)((uint8_t *)box.pBits + z * box.SlicePitch + y * box.RowPitch))[x] = z ? 0xff00ff00 : 0xffff0000;
    EXPECT(volume->lpVtbl->UnlockBox(volume, 0) == D3D_OK);
    IDirect3DVolume9 *level = NULL;
    D3DVOLUME_DESC vdesc;
    EXPECT(volume->lpVtbl->GetVolumeLevel(volume, 0, &level) == D3D_OK && level->lpVtbl->GetDesc(level, &vdesc) == D3D_OK && vdesc.Depth == 2);
    level->lpVtbl->Release(level);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)volume) == D3D_OK);
    if (draw_quad(device, 0.5f, 0.5f, 0.75f)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0x00ff00, 0);
    if (draw_quad(device, 0.5f, 0.5f, 0.25f)) return 1;
    if (read_surface(device, back, pixels)) return 1;
    EXPECT_RECT(pixels, 0, 0, SIZE, SIZE, 0xff0000, 0);
    // UpdateTexture into a DYNAMIC DEFAULT volume texture: its next lock reads what was copied.
    {
        IDirect3DVolumeTexture9 *from_volume = NULL, *to_volume = NULL;
        D3DLOCKED_BOX filled;
        EXPECT(device->lpVtbl->CreateVolumeTexture(device, 2, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &from_volume, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->CreateVolumeTexture(device, 2, 2, 2, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &to_volume, NULL) == D3D_OK);
        EXPECT(from_volume->lpVtbl->LockBox(from_volume, 0, &filled, NULL, 0) == D3D_OK);
        *(uint32_t *)filled.pBits = 0x11223344;
        EXPECT(from_volume->lpVtbl->UnlockBox(from_volume, 0) == D3D_OK);
        EXPECT(to_volume->lpVtbl->LockBox(to_volume, 0, &filled, NULL, 0) == D3D_OK);
        *(uint32_t *)filled.pBits = 0x44332211;
        EXPECT(to_volume->lpVtbl->UnlockBox(to_volume, 0) == D3D_OK);
        EXPECT(device->lpVtbl->UpdateTexture(device, (IDirect3DBaseTexture9 *)from_volume, (IDirect3DBaseTexture9 *)to_volume) == D3D_OK);
        EXPECT(to_volume->lpVtbl->LockBox(to_volume, 0, &filled, NULL, D3DLOCK_READONLY) == D3D_OK && *(uint32_t *)filled.pBits == 0x11223344);
        EXPECT(to_volume->lpVtbl->UnlockBox(to_volume, 0) == D3D_OK);
        from_volume->lpVtbl->Release(from_volume);
        to_volume->lpVtbl->Release(to_volume);
    }
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);

    // A light never set fails, LightEnable makes one, enabled is 128.
    D3DMATERIAL9 material, got_material;
    memset(&material, 0, sizeof material);
    material.Diffuse.r = 0.5f;
    EXPECT(device->lpVtbl->SetMaterial(device, &material) == D3D_OK && device->lpVtbl->GetMaterial(device, &got_material) == D3D_OK &&
        got_material.Diffuse.r == 0.5f);
    D3DLIGHT9 light;
    BOOL enabled = 7;
    EXPECT(device->lpVtbl->GetLight(device, 3, &light) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->LightEnable(device, 3, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->GetLight(device, 3, &light) == D3D_OK && light.Type == D3DLIGHT_DIRECTIONAL && light.Direction.z == 1);
    EXPECT(device->lpVtbl->GetLightEnable(device, 3, &enabled) == D3D_OK && enabled == 128);
    light.Type = (D3DLIGHTTYPE)9;
    EXPECT(device->lpVtbl->SetLight(device, 0, &light) == D3DERR_INVALIDCALL);
    DWORD passes = 0;
    EXPECT(device->lpVtbl->ValidateDevice(device, &passes) == D3D_OK && passes == 1);

    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    EXPECT(volume->lpVtbl->Release(volume) == 0 && cube->lpVtbl->Release(cube) == 0);
    EXPECT(gpu->lpVtbl->Release(gpu) == 0 && staging->lpVtbl->Release(staging) == 0);
    system->lpVtbl->Release(system);
    plain->lpVtbl->Release(plain);
    back->lpVtbl->Release(back);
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
    printf("d3d9 copies: ok\n");
    return 0;
}
