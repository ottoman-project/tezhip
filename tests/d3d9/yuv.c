// Tezhip's Direct3D 9 YUV surfaces: YUY2 and UYVY offscreen plain surfaces
// answered as surfaces (not textures nor render targets) and as converting to RGB; a 4x2 surface's pairs, one
// black and white (Y0 apart from Y1), one red, a row of blue, converted by StretchRect 1:1 and scaled 2:1 (BT.601,
// limited range in, full range out); ColorFill of the whole and of a rectangle, read back through a lock and
// converted; and the refusals (YUV textures and render targets, StretchRect into a YUV surface or a plain RGB one).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define YUY2 ((D3DFORMAT)MAKEFOURCC('Y', 'U', 'Y', '2'))
#define UYVY ((D3DFORMAT)MAKEFOURCC('U', 'Y', 'V', 'Y'))

static uint32_t pixels[8 * 4];

// BT.601's conversion of (y, u, v), as 0x00RRGGBB.
static uint32_t rgb(int y, int u, int v) {
    const double c = 1.164383 * (y - 16), d = u - 128, e = v - 128;
    const double channels[3] = {c + 1.596027 * e, c - 0.391762 * d - 0.812968 * e, c + 2.017232 * d};
    uint32_t out = 0;
    for (int k = 0; k < 3; k++) {
        const double x = channels[k] < 0 ? 0 : channels[k] > 255 ? 255 : channels[k];
        out = (out << 8) | (uint32_t)(x + 0.5);
    }
    return out;
}

static int near(uint32_t got, uint32_t want) {
    for (int shift = 0; shift < 24; shift += 8)
        if (abs((int)((got >> shift) & 0xff) - (int)((want >> shift) & 0xff)) > 2) return 0;
    return 1;
}

// `target` (width x height) read back into `pixels`.
static int read_target(IDirect3DDevice9 *device, IDirect3DSurface9 *target, UINT width, UINT height) {
    IDirect3DSurface9 *copy = NULL;
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, width, height, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, target, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    for (UINT y = 0; y < height; y++)
        for (UINT x = 0; x < width; x++) pixels[y * width + x] = ((const uint32_t *)((const uint8_t *)locked.pBits + y * locked.Pitch))[x] & 0xffffff;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    return 0;
}

#define EXPECT_PIXEL(index, want) do { if (!near(pixels[index], want)) { \
    fprintf(stderr, "%s:%d: pixel %d %06x, expected %06x\n", __FILE__, __LINE__, (int)(index), pixels[index], (unsigned)(want)); return 1; } } while (0)

// One pair's bytes in `format`'s order.
static void put_pair(uint8_t *at, D3DFORMAT format, uint8_t y0, uint8_t u, uint8_t y1, uint8_t v) {
    const uint8_t yuy2[4] = {y0, u, y1, v}, uyvy[4] = {u, y0, v, y1};
    memcpy(at, format == YUY2 ? yuy2 : uyvy, 4);
}

static int run(IDirect3DDevice9 *device, D3DFORMAT format) {
    IDirect3DSurface9 *surface = NULL, *small = NULL, *large = NULL, *plain = NULL;
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, 4, 2, format, D3DPOOL_DEFAULT, &surface, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->CreateRenderTarget(device, 4, 2, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &small, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->CreateRenderTarget(device, 8, 4, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &large, NULL) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(surface->lpVtbl->LockRect(surface, &locked, NULL, 0) == D3D_OK && locked.Pitch >= 8);
    uint8_t *bytes = locked.pBits;
    put_pair(bytes, format, 0x10, 0x80, 0xeb, 0x80);
    put_pair(bytes + 4, format, 0x51, 0x5a, 0x51, 0xf0);
    put_pair(bytes + locked.Pitch, format, 0x29, 0xf0, 0x29, 0x6e);
    put_pair(bytes + locked.Pitch + 4, format, 0x29, 0xf0, 0x29, 0x6e);
    EXPECT(surface->lpVtbl->UnlockRect(surface) == D3D_OK);
    // A lock of half a pair is refused (DEFAULT pool).
    RECT half = {1, 0, 2, 1};
    EXPECT(surface->lpVtbl->LockRect(surface, &locked, &half, 0) == D3DERR_INVALIDCALL);
    const uint32_t black = rgb(0x10, 0x80, 0x80), white = rgb(0xeb, 0x80, 0x80), red = rgb(0x51, 0x5a, 0xf0), blue = rgb(0x29, 0xf0, 0x6e);

    EXPECT(device->lpVtbl->StretchRect(device, surface, NULL, small, NULL, D3DTEXF_POINT) == D3D_OK);
    if (read_target(device, small, 4, 2)) return 1;
    EXPECT_PIXEL(0, black); EXPECT_PIXEL(1, white); EXPECT_PIXEL(2, red); EXPECT_PIXEL(3, red);
    for (int x = 0; x < 4; x++) EXPECT_PIXEL(4 + x, blue);
    // Scaled 2:1: each pixel twice across and down.
    EXPECT(device->lpVtbl->StretchRect(device, surface, NULL, large, NULL, D3DTEXF_POINT) == D3D_OK);
    if (read_target(device, large, 8, 4)) return 1;
    EXPECT_PIXEL(0, black); EXPECT_PIXEL(1, black); EXPECT_PIXEL(2, white); EXPECT_PIXEL(3, white);
    EXPECT_PIXEL(8 + 4, red); EXPECT_PIXEL(8 + 7, red); EXPECT_PIXEL(3 * 8, blue); EXPECT_PIXEL(3 * 8 + 7, blue);

    // ColorFill takes (Y, U, V): the whole white, then the right pair red; the lock reads the pairs as filled.
    EXPECT(device->lpVtbl->ColorFill(device, surface, NULL, 0x00eb8080) == D3D_OK);
    RECT right = {2, 0, 4, 2};
    EXPECT(device->lpVtbl->ColorFill(device, surface, &right, 0x00515af0) == D3D_OK);
    EXPECT(surface->lpVtbl->LockRect(surface, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    uint8_t want[8];
    put_pair(want, format, 0xeb, 0x80, 0xeb, 0x80);
    put_pair(want + 4, format, 0x51, 0x5a, 0x51, 0xf0);
    if (memcmp(locked.pBits, want, 8) != 0) {
        const uint8_t *got = locked.pBits;
        fprintf(stderr, "filled bytes %02x %02x %02x %02x %02x %02x %02x %02x\n", got[0], got[1], got[2], got[3], got[4], got[5], got[6], got[7]);
        return 1;
    }
    EXPECT(surface->lpVtbl->UnlockRect(surface) == D3D_OK);
    EXPECT(device->lpVtbl->StretchRect(device, surface, NULL, small, NULL, D3DTEXF_POINT) == D3D_OK);
    if (read_target(device, small, 4, 2)) return 1;
    EXPECT_PIXEL(0, white); EXPECT_PIXEL(1, white); EXPECT_PIXEL(2, red); EXPECT_PIXEL(7, red);

    // Refused: into a YUV surface, into a plain RGB surface.
    EXPECT(device->lpVtbl->StretchRect(device, small, NULL, surface, NULL, D3DTEXF_POINT) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, 4, 2, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &plain, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->StretchRect(device, surface, NULL, plain, NULL, D3DTEXF_POINT) == D3DERR_INVALIDCALL);
    plain->lpVtbl->Release(plain);
    large->lpVtbl->Release(large);
    small->lpVtbl->Release(small);
    surface->lpVtbl->Release(surface);
    return 0;
}

int main(void) {
    void *layer = layer_metal(8, 8);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    const D3DFORMAT formats[2] = {YUY2, UYVY};
    for (int f = 0; f < 2; f++) {
        EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_SURFACE, formats[f]) == D3D_OK);
        EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, formats[f]) == D3DERR_NOTAVAILABLE);
        EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, formats[f]) == D3DERR_NOTAVAILABLE);
        EXPECT(d3d->lpVtbl->CheckDeviceFormatConversion(d3d, 0, D3DDEVTYPE_HAL, formats[f], D3DFMT_X8R8G8B8) == D3D_OK);
        EXPECT(d3d->lpVtbl->CheckDeviceFormatConversion(d3d, 0, D3DDEVTYPE_HAL, formats[f], D3DFMT_R5G6B5) == D3D_OK);
        EXPECT(d3d->lpVtbl->CheckDeviceFormatConversion(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, formats[f]) == D3DERR_NOTAVAILABLE);
    }
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = 8;
    parameters.BackBufferHeight = 8;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);
    for (int f = 0; f < 2; f++) {
        if (run(device, formats[f])) { fprintf(stderr, "format %s\n", f == 0 ? "YUY2" : "UYVY"); return 1; }
        IDirect3DTexture9 *texture = NULL;
        IDirect3DSurface9 *target = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 1, 0, formats[f], D3DPOOL_DEFAULT, &texture, NULL) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->CreateRenderTarget(device, 4, 4, formats[f], D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL) == D3DERR_INVALIDCALL);
    }
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 YUV surfaces: ok\n");
    return 0;
}
