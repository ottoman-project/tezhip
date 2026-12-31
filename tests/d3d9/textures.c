// Tezhip's Direct3D 9 textures: 2D textures in each pool, their levels as surfaces, locks
// uploading what they wrote (staged, so a texture relocked in one frame keeps each draw's contents), and
// sampling through the tile shaders (tests/d3d9/tile.hlsl): sampler states (point filtering, WRAP and CLAMP,
// the largest mip level), formats read through their swizzles (X8R8G8B8's alpha, L8), an unbound sampler's
// opaque black, and a texture with a constant in one pixel shader.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 8

static ULONG refs(IUnknown *object) { object->lpVtbl->AddRef(object); return object->lpVtbl->Release(object); }

static DWORD *load(const char *directory, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/tile.%s.d3dbc", directory, name);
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

struct vertex { float x, y, z, u, v; };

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

// Pixel (x, y) is `want` (within 1 a channel).
static int pixel_is(const uint32_t *pixels, int x, int y, uint32_t want, int line) {
    uint32_t got = pixels[y * SIZE + x];
    for (int shift = 0; shift < 24; shift += 8) {
        int a = (int)((got >> shift) & 0xff), b = (int)((want >> shift) & 0xff);
        if (a - b > 1 || b - a > 1) {
            fprintf(stderr, "line %d: pixel (%d, %d) is %06x, expected %06x\n", line, x, y, got, want);
            return 1;
        }
    }
    return 0;
}
#define EXPECT_PIXEL(pixels, x, y, want) EXPECT(pixel_is(pixels, x, y, want, __LINE__) == 0)

// Each column x of rows 0 and 1 (texel row 0, at v below 0.5) reads columns[x].
static int columns_are(const uint32_t *pixels, const uint32_t *columns, int line) {
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < SIZE; x++)
            if (pixel_is(pixels, x, y, columns[x], line)) return 1;
    return 0;
}

// Fills level `level` of `texture` (4 bytes a texel) with `texels`, row by row.
static int fill(IDirect3DTexture9 *texture, UINT level, const uint32_t *texels, UINT width, UINT height, DWORD flags) {
    D3DLOCKED_RECT locked;
    EXPECT(texture->lpVtbl->LockRect(texture, level, &locked, NULL, flags) == D3D_OK);
    for (UINT y = 0; y < height; y++) memcpy((uint8_t *)locked.pBits + y * locked.Pitch, texels + y * width, width * 4);
    EXPECT(texture->lpVtbl->UnlockRect(texture, level) == D3D_OK);
    return 0;
}

static int draw(IDirect3DDevice9 *device, UINT first) {
    EXPECT(device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLESTRIP, first, 2) == D3D_OK);
    return 0;
}

static int run(IDirect3D9 *d3d, HWND window, const char *directory, DWORD flags) {
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = SIZE;
    parameters.BackBufferHeight = SIZE;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, flags, &parameters, &device) == D3D_OK);

    DWORD *vs_code = load(directory, "vs_main"), *ps_code = load(directory, "ps_main"), *tint_code = load(directory, "ps_tint");
    EXPECT(vs_code && ps_code && tint_code);
    IDirect3DVertexShader9 *vs = NULL;
    IDirect3DPixelShader9 *ps = NULL, *tint = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs_code, &vs) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_code, &ps) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, tint_code, &tint) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, vs) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps) == D3D_OK);
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 12, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
        D3DDECL_END()};
    IDirect3DVertexDeclaration9 *declaration = NULL;
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, elements, &declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, declaration) == D3D_OK);
    // The whole target with coordinates 0 to 1, then 0 to 2; then its left and right halves.
    const struct vertex quads[16] = {
        {-1, 1, 0, 0, 0}, {1, 1, 0, 1, 0}, {-1, -1, 0, 0, 1}, {1, -1, 0, 1, 1},
        {-1, 1, 0, 0, 0}, {1, 1, 0, 2, 0}, {-1, -1, 0, 0, 2}, {1, -1, 0, 2, 2},
        {-1, 1, 0, 0, 0}, {0, 1, 0, 1, 0}, {-1, -1, 0, 0, 1}, {0, -1, 0, 1, 1},
        {0, 1, 0, 0, 0}, {1, 1, 0, 1, 0}, {0, -1, 0, 0, 1}, {1, -1, 0, 1, 1}};
    IDirect3DVertexBuffer9 *vb = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof quads, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &vb, NULL) == D3D_OK);
    void *data = NULL;
    EXPECT(vb->lpVtbl->Lock(vb, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, quads, sizeof quads);
    EXPECT(vb->lpVtbl->Unlock(vb) == D3D_OK);
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, vb, 0, sizeof(struct vertex)) == D3D_OK);
    uint32_t pixels[SIZE * SIZE];

    // A MANAGED 2x2 texture: its level a surface counted in the texture, its description, its texels.
    IDirect3DTexture9 *texture = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 0, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, NULL) == D3DERR_INVALIDCALL);
    // YUY2 and UYVY: SCRATCH resources alone (2 bytes a texel, rows 4-byte aligned), not offered for any use.
    {
        IDirect3DTexture9 *yuv = NULL;
        IDirect3DCubeTexture9 *yuv_cube = NULL;
        IDirect3DVolumeTexture9 *yuv_volume = NULL;
        IDirect3DSurface9 *yuv_plain = NULL;
        D3DLOCKED_RECT yuv_lock;
        EXPECT(device->lpVtbl->CreateTexture(device, 7, 5, 1, 0, D3DFMT_YUY2, D3DPOOL_SCRATCH, &yuv, NULL) == D3D_OK);
        EXPECT(yuv->lpVtbl->LockRect(yuv, 0, &yuv_lock, NULL, 0) == D3D_OK && yuv_lock.Pitch == 16);
        EXPECT(yuv->lpVtbl->UnlockRect(yuv, 0) == D3D_OK);
        yuv->lpVtbl->Release(yuv);
        yuv = NULL;
        EXPECT(device->lpVtbl->CreateCubeTexture(device, 4, 1, 0, D3DFMT_UYVY, D3DPOOL_SCRATCH, &yuv_cube, NULL) == D3D_OK);
        yuv_cube->lpVtbl->Release(yuv_cube);
        EXPECT(device->lpVtbl->CreateVolumeTexture(device, 4, 4, 2, 1, 0, D3DFMT_YUY2, D3DPOOL_SCRATCH, &yuv_volume, NULL) == D3D_OK);
        yuv_volume->lpVtbl->Release(yuv_volume);
        yuv_volume = NULL;
        // DYNAMIC SCRATCH volume textures are refused.
        EXPECT(device->lpVtbl->CreateVolumeTexture(device, 4, 4, 2, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_SCRATCH, &yuv_volume, NULL) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, 8, 8, D3DFMT_UYVY, D3DPOOL_SCRATCH, &yuv_plain, NULL) == D3D_OK);
        yuv_plain->lpVtbl->Release(yuv_plain);
        yuv_plain = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 1, 0, D3DFMT_YUY2, D3DPOOL_SYSTEMMEM, &yuv, NULL) == D3DERR_INVALIDCALL && yuv == NULL);
        // DEFAULT-pool YUV plain surfaces are made (d3d9_yuv checks them); MANAGED ones are not.
        EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, 8, 8, D3DFMT_YUY2, D3DPOOL_MANAGED, &yuv_plain, NULL) == D3DERR_INVALIDCALL);
        IDirect3D9 *owner = NULL;
        EXPECT(device->lpVtbl->GetDirect3D(device, &owner) == D3D_OK);
        EXPECT(owner->lpVtbl->CheckDeviceFormat(owner, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_YUY2) == D3DERR_NOTAVAILABLE);
        owner->lpVtbl->Release(owner);
    }
    // NULL render targets (no memory, for depth-only passes): surfaces and textures, matched with depth formats, a
    // surface's lock giving scratch memory; the texture bound reads as unbound, its level a render target.
    {
        const D3DFORMAT null_format = (D3DFORMAT)MAKEFOURCC('N', 'U', 'L', 'L');
        IDirect3D9 *owner = NULL;
        EXPECT(device->lpVtbl->GetDirect3D(device, &owner) == D3D_OK);
        EXPECT(owner->lpVtbl->CheckDeviceFormat(owner, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, null_format) == D3D_OK);
        EXPECT(owner->lpVtbl->CheckDepthStencilMatch(owner, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, null_format, D3DFMT_D24S8) == D3D_OK);
        owner->lpVtbl->Release(owner);
        IDirect3DSurface9 *null_surface = NULL, *null_level = NULL, *old_target = NULL;
        D3DLOCKED_RECT null_lock;
        EXPECT(device->lpVtbl->CreateRenderTarget(device, 16, 16, null_format, D3DMULTISAMPLE_NONE, 0, TRUE, &null_surface, NULL) == D3D_OK);
        EXPECT(null_surface->lpVtbl->LockRect(null_surface, &null_lock, NULL, 0) == D3D_OK && null_lock.Pitch != 0 && null_lock.pBits != NULL);
        EXPECT(null_surface->lpVtbl->UnlockRect(null_surface) == D3D_OK);
        null_surface->lpVtbl->Release(null_surface);
        IDirect3DTexture9 *null_texture = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 16, 16, 1, D3DUSAGE_RENDERTARGET, null_format, D3DPOOL_DEFAULT, &null_texture, NULL) == D3D_OK);
        EXPECT(null_texture->lpVtbl->GetSurfaceLevel(null_texture, 0, &null_level) == D3D_OK);
        EXPECT(device->lpVtbl->GetRenderTarget(device, 0, &old_target) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderTarget(device, 0, null_level) == D3D_OK);
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff00ff00, 1.0f, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderTarget(device, 0, old_target) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)null_texture) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
        old_target->lpVtbl->Release(old_target);
        null_level->lpVtbl->Release(null_level);
        null_texture->lpVtbl->Release(null_texture);
    }
    // MANAGED resources keep their priorities (SetPriority answering the old one); the others answer 0.
    {
        IDirect3DTexture9 *kept_priority = NULL, *no_priority = NULL;
        IDirect3DVertexBuffer9 *buffer_priority = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &kept_priority, NULL) == D3D_OK);
        EXPECT(kept_priority->lpVtbl->SetPriority(kept_priority, 3) == 0 && kept_priority->lpVtbl->SetPriority(kept_priority, 5) == 3);
        EXPECT(kept_priority->lpVtbl->GetPriority(kept_priority) == 5);
        kept_priority->lpVtbl->Release(kept_priority);
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &no_priority, NULL) == D3D_OK);
        EXPECT(no_priority->lpVtbl->SetPriority(no_priority, 3) == 0 && no_priority->lpVtbl->GetPriority(no_priority) == 0);
        no_priority->lpVtbl->Release(no_priority);
        EXPECT(device->lpVtbl->CreateVertexBuffer(device, 16, 0, 0, D3DPOOL_MANAGED, &buffer_priority, NULL) == D3D_OK);
        EXPECT(buffer_priority->lpVtbl->SetPriority(buffer_priority, 2) == 0 && buffer_priority->lpVtbl->GetPriority(buffer_priority) == 2);
        buffer_priority->lpVtbl->Release(buffer_priority);
    }
    // Palettes are stored (P8 textures are not offered): entries with flags other than 0xFF are refused (no
    // ALPHAPALETTE), an unset palette reads as refused, the current palette starts at 0xFFFF.
    {
        PALETTEENTRY entries[256], read[256];
        UINT current = 0;
        for (int k = 0; k < 256; k++) { entries[k].peRed = k; entries[k].peGreen = 255 - k; entries[k].peBlue = k / 2; entries[k].peFlags = 0xff; }
        EXPECT(device->lpVtbl->GetCurrentTexturePalette(device, &current) == D3D_OK && current == 0xffff);
        EXPECT(device->lpVtbl->SetPaletteEntries(device, 3, entries) == D3D_OK);
        EXPECT(device->lpVtbl->GetPaletteEntries(device, 3, read) == D3D_OK && read[7].peGreen == 248 && read[200].peBlue == 100);
        EXPECT(device->lpVtbl->GetPaletteEntries(device, 4, read) == D3DERR_INVALIDCALL);
        entries[9].peFlags = 9;
        EXPECT(device->lpVtbl->SetPaletteEntries(device, 3, entries) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->SetCurrentTexturePalette(device, 3) == D3D_OK);
        EXPECT(device->lpVtbl->GetCurrentTexturePalette(device, &current) == D3D_OK && current == 3);
    }
    // A Direct3D 9 device answers E_NOTIMPL to shared handles.
    {
        HANDLE handle = NULL;
        IDirect3DTexture9 *shared_texture = NULL;
        IDirect3DVertexBuffer9 *shared_buffer = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &shared_texture, &handle) == E_NOTIMPL);
        EXPECT(device->lpVtbl->CreateVertexBuffer(device, 16, 0, 0, D3DPOOL_SYSTEMMEM, &shared_buffer, &handle) == E_NOTIMPL);
    }
    // GetAvailableTextureMem falls by what DEFAULT textures take, and rises again as they go.
    {
        UINT before = device->lpVtbl->GetAvailableTextureMem(device);
        IDirect3DTexture9 *big = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 1024, 1024, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &big, NULL) == D3D_OK);
        UINT during = device->lpVtbl->GetAvailableTextureMem(device);
        EXPECT(before > during && before - during >= 4u << 20);
        big->lpVtbl->Release(big);
        EXPECT(device->lpVtbl->GetAvailableTextureMem(device) == before);
    }
    // A DEFAULT texture's lock checks its rectangle: past a DXT level smaller than a block, refused; GetDC's refusal
    // leaves its output.
    {
        IDirect3DTexture9 *blocks = NULL;
        IDirect3DSurface9 *level0 = NULL;
        D3DLOCKED_RECT small;
        const RECT inside = {0, 0, 2, 2}, past = {0, 0, 4, 4};
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 2, D3DUSAGE_DYNAMIC, D3DFMT_DXT1, D3DPOOL_DEFAULT, &blocks, NULL) == D3D_OK);
        EXPECT(blocks->lpVtbl->LockRect(blocks, 1, &small, &inside, 0) == D3D_OK);
        EXPECT(blocks->lpVtbl->UnlockRect(blocks, 1) == D3D_OK);
        EXPECT(blocks->lpVtbl->LockRect(blocks, 1, &small, &past, 0) == D3DERR_INVALIDCALL);
        EXPECT(blocks->lpVtbl->GetSurfaceLevel(blocks, 0, &level0) == D3D_OK);
        HDC dc = (HDC)(uintptr_t)0xdeadbeef;
        EXPECT(level0->lpVtbl->GetDC(level0, &dc) == D3DERR_INVALIDCALL && dc == (HDC)(uintptr_t)0xdeadbeef);
        level0->lpVtbl->Release(level0);
        blocks->lpVtbl->Release(blocks);
    }
    // SetTexture reads no vtable: a texture whose vtable the program overwrote binds.
    {
        IDirect3DTexture9 *odd = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &odd, NULL) == D3D_OK);
        const IDirect3DTexture9Vtbl *kept_vtbl = odd->lpVtbl;
        odd->lpVtbl = (const IDirect3DTexture9Vtbl *)0xdeadbeef;
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)odd) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
        odd->lpVtbl = kept_vtbl;
        odd->lpVtbl->Release(odd);
    }
    // AUTOGENMIPMAP: one level, in DEFAULT or MANAGED; not in SYSTEMMEM, not on volume textures.
    {
        IDirect3DTexture9 *autogen = NULL;
        IDirect3DVolumeTexture9 *autogen_volume = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &autogen, NULL) == D3D_OK);
        EXPECT(autogen->lpVtbl->GetLevelCount(autogen) == 1);
        autogen->lpVtbl->Release(autogen);
        autogen = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &autogen, NULL) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->CreateVolumeTexture(device, 8, 8, 8, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &autogen_volume, NULL) == D3DERR_INVALIDCALL);
    }
    EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, NULL) == D3D_OK);
    EXPECT(texture->lpVtbl->GetLevelCount(texture) == 2);
    D3DSURFACE_DESC desc;
    EXPECT(texture->lpVtbl->GetLevelDesc(texture, 1, &desc) == D3D_OK && desc.Width == 1 && desc.Height == 1 && desc.Pool == D3DPOOL_MANAGED);
    EXPECT(texture->lpVtbl->GetLevelDesc(texture, 2, &desc) == D3DERR_INVALIDCALL);
    IDirect3DSurface9 *level = NULL;
    EXPECT(texture->lpVtbl->GetSurfaceLevel(texture, 0, &level) == D3D_OK && refs((IUnknown *)texture) == 2);
    IDirect3DTexture9 *container = NULL;
    EXPECT(level->lpVtbl->GetContainer(level, &IID_IDirect3DTexture9, (void **)&container) == D3D_OK && container == texture);
    container->lpVtbl->Release(container);
    EXPECT(level->lpVtbl->Release(level) == 1);
    const uint32_t texels[4] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffffff};
    if (fill(texture, 0, texels, 2, 2, 0)) return 1;
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)texture) == D3D_OK);
    EXPECT(refs((IUnknown *)texture) == 1);
    IDirect3DBaseTexture9 *bound = NULL;
    EXPECT(device->lpVtbl->GetTexture(device, 0, &bound) == D3D_OK && bound == (IDirect3DBaseTexture9 *)texture);
    bound->lpVtbl->Release(bound);

    // Point sampling: the quadrants are the texels (Direct3D 9's centres read texel x at x / 8).
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    if (draw(device, 0)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_PIXEL(pixels, 0, 0, 0xff0000);
    EXPECT_PIXEL(pixels, 7, 0, 0x00ff00);
    EXPECT_PIXEL(pixels, 3, 4, 0x0000ff);
    EXPECT_PIXEL(pixels, 4, 7, 0xffffff);
    // Coordinates 0 to 2: WRAP repeats the texels, CLAMP holds the last past 1.
    if (draw(device, 4)) return 1;
    if (read_back(device, pixels)) return 1;
    const uint32_t wrapped[SIZE] = {0xff0000, 0xff0000, 0x00ff00, 0x00ff00, 0xff0000, 0xff0000, 0x00ff00, 0x00ff00};
    EXPECT(columns_are(pixels, wrapped, __LINE__) == 0);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP) == D3D_OK);
    DWORD value = 0;
    EXPECT(device->lpVtbl->GetSamplerState(device, 0, D3DSAMP_ADDRESSU, &value) == D3D_OK && value == D3DTADDRESS_CLAMP);
    if (draw(device, 4)) return 1;
    if (read_back(device, pixels)) return 1;
    const uint32_t clamped[SIZE] = {0xff0000, 0xff0000, 0x00ff00, 0x00ff00, 0x00ff00, 0x00ff00, 0x00ff00, 0x00ff00};
    EXPECT(columns_are(pixels, clamped, __LINE__) == 0);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP) == D3D_OK);
    EXPECT(device->lpVtbl->SetSamplerState(device, 21, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP) == D3DERR_INVALIDCALL);

    // The tint shader: the texture times c0, both bound for one draw.
    const float green[4] = {0, 1, 0, 1};
    EXPECT(device->lpVtbl->SetPixelShaderConstantF(device, 0, green, 1) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, tint) == D3D_OK);
    if (draw(device, 0)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_PIXEL(pixels, 0, 0, 0x000000);
    EXPECT_PIXEL(pixels, 7, 0, 0x00ff00);
    EXPECT_PIXEL(pixels, 7, 7, 0x00ff00);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps) == D3D_OK);

    // Mip levels: a 4x4 texture whose three levels are red, green and blue (magnified, so read from the first level
    // sampling may use). With a mip filter, MAXMIPLEVEL picks it, or the texture's LOD when that is larger; without
    // one, the LOD alone does, MAXMIPLEVEL ignored.
    IDirect3DTexture9 *mips = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 3, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &mips, NULL) == D3D_OK);
    uint32_t solid[16];
    const uint32_t level_colors[3] = {0xffff0000, 0xff00ff00, 0xff0000ff};
    for (UINT l = 0; l < 3; l++) {
        for (int i = 0; i < 16; i++) solid[i] = level_colors[l];
        if (fill(mips, l, solid, 4 >> l, 4 >> l, 0)) return 1;
    }
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)mips) == D3D_OK);
    const uint32_t expected_levels[3] = {0xff0000, 0x00ff00, 0x0000ff};
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MIPFILTER, D3DTEXF_POINT) == D3D_OK);
    for (DWORD l = 0; l < 3; l++) {
        EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MAXMIPLEVEL, l) == D3D_OK);
        if (draw(device, 0)) return 1;
        if (read_back(device, pixels)) return 1;
        EXPECT_PIXEL(pixels, 5, 2, expected_levels[l]);
    }
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MAXMIPLEVEL, 1) == D3D_OK);
    EXPECT(mips->lpVtbl->SetLOD(mips, 2) == 0);
    if (draw(device, 0)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_PIXEL(pixels, 5, 2, 0x0000ff);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE) == D3D_OK);
    EXPECT(mips->lpVtbl->SetLOD(mips, 0) == 2);
    if (draw(device, 0)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_PIXEL(pixels, 5, 2, 0xff0000);
    EXPECT(mips->lpVtbl->SetLOD(mips, 1) == 0);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MAXMIPLEVEL, 2) == D3D_OK);
    if (draw(device, 0)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_PIXEL(pixels, 5, 2, 0x00ff00);
    EXPECT(mips->lpVtbl->SetLOD(mips, 0) == 1);
    EXPECT(device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MAXMIPLEVEL, 0) == D3D_OK);

    // Formats through their swizzles: X8R8G8B8 reads alpha 1 (blended as SRCALPHA over black, its texels with
    // alpha bytes 0 stay whole), L8 reads its value in red, green and blue.
    IDirect3DTexture9 *opaque = NULL, *luminance = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &opaque, NULL) == D3D_OK);
    const uint32_t no_alpha[4] = {0x00ff0000, 0x00ff0000, 0x00ff0000, 0x00ff0000};
    if (fill(opaque, 0, no_alpha, 2, 2, 0)) return 1;
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)opaque) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, TRUE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA) == D3D_OK);
    if (draw(device, 0)) return 1;
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, FALSE) == D3D_OK);
    if (read_back(device, pixels)) return 1;
    EXPECT_PIXEL(pixels, 3, 3, 0xff0000);
    EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_L8, D3DPOOL_MANAGED, &luminance, NULL) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(luminance->lpVtbl->LockRect(luminance, 0, &locked, NULL, 0) == D3D_OK);
    for (int y = 0; y < 2; y++) memset((uint8_t *)locked.pBits + y * locked.Pitch, 0x80, 2);
    EXPECT(luminance->lpVtbl->UnlockRect(luminance, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)luminance) == D3D_OK);
    if (draw(device, 0)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_PIXEL(pixels, 3, 3, 0x808080);

    // A DYNAMIC texture relocked between draws in one frame: each draw reads what was written before it.
    IDirect3DTexture9 *dynamic = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 1, 1, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &dynamic, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)dynamic) == D3D_OK);
    const uint32_t yellow = 0xffffff00, cyan = 0xff00ffff;
    if (fill(dynamic, 0, &yellow, 1, 1, D3DLOCK_DISCARD) || draw(device, 8)) return 1;
    if (fill(dynamic, 0, &cyan, 1, 1, D3DLOCK_DISCARD) || draw(device, 12)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_PIXEL(pixels, 1, 1, 0xffff00);
    EXPECT_PIXEL(pixels, 6, 6, 0x00ffff);

    // A DEFAULT texture does not lock; an unbound sampler reads opaque black.
    IDirect3DTexture9 *fixed = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &fixed, NULL) == D3D_OK);
    EXPECT(fixed->lpVtbl->LockRect(fixed, 0, &locked, NULL, 0) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xffffffff, 1, 0) == D3D_OK);
    if (draw(device, 0)) return 1;
    if (read_back(device, pixels)) return 1;
    EXPECT_PIXEL(pixels, 4, 4, 0x000000);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3D_OK);

    IDirect3DTexture9 *all[6] = {texture, mips, opaque, luminance, dynamic, fixed};
    for (int i = 0; i < 6; i++) EXPECT(all[i]->lpVtbl->Release(all[i]) == 0);
    vb->lpVtbl->Release(vb);
    declaration->lpVtbl->Release(declaration);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);
    tint->lpVtbl->Release(tint);
    EXPECT(device->lpVtbl->Release(device) == 0);
    free(vs_code);
    free(ps_code);
    free(tint_code);
    return 0;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d9";
    void *layer = layer_metal(SIZE, SIZE);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    EXPECT(d3d != NULL);
    if (run(d3d, window, directory, D3DCREATE_HARDWARE_VERTEXPROCESSING)) return 1;
    if (run(d3d, window, directory, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED)) return 1;
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 textures: ok\n");
    return 0;
}
