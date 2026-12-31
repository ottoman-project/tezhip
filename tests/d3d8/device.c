// Tezhip's Direct3D 8: Direct3D 8 over the Direct3D 9 implementation, on a windowless
// CAMetalLayer (tests/vulkan/layer.m). IDirect3D8's adapter and D3DCAPS8; a windowed device, its present parameters
// completed; Clear and draws read back through CopyRects into image surfaces; the fixed-function pipeline set by an
// FVF handle; a vertex shader handle made from D3DVSD tokens and a vs_1_1 function without dcl, and a ps_1_1 pixel
// shader handle; SetIndices' base vertex index; a texture sampled with Direct3D 8's sampler stage states; ZBIAS; state
// block tokens holding handles; QueryInterface and GetContainer answering Direct3D 8's interfaces; and a device whose
// handles do not hold it; ProcessVertices into an FVF buffer.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d8.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

/* The GPU's own vendor: Apple's but on Linux. */
#if defined(__linux__) || defined(HOST_LINUX)
#define GPU_VENDOR(id) ((id) == 0x10de || (id) == 0x1002 || (id) == 0x8086)
#else
#define GPU_VENDOR(id) ((id) == 0x106b)
#endif
#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static ULONG refs(IUnknown *object) { object->lpVtbl->AddRef(object); return object->lpVtbl->Release(object); }

// The back buffer's pixel (x, y), 0x00RRGGBB, through CopyRects into an image surface.
static int pixel(IDirect3DDevice8 *device, UINT x, UINT y, uint32_t *out) {
    IDirect3DSurface8 *back = NULL, *image = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateImageSurface(device, 8, 4, D3DFMT_X8R8G8B8, &image) == D3D_OK);
    EXPECT(device->lpVtbl->CopyRects(device, back, NULL, 0, image, NULL) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(image->lpVtbl->LockRect(image, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    *out = ((const uint32_t *)((const uint8_t *)locked.pBits + y * locked.Pitch))[x] & 0x00ffffffu;
    EXPECT(image->lpVtbl->UnlockRect(image) == D3D_OK);
    image->lpVtbl->Release(image);
    back->lpVtbl->Release(back);
    return 0;
}
#define EXPECT_PIXEL(x, y, color) do { uint32_t got_ = 0; if (pixel(device, x, y, &got_)) return 1; \
    if (got_ != (color)) { fprintf(stderr, "%s:%d: pixel (%d, %d) is %06x, expected %06x\n", __FILE__, __LINE__, x, y, got_, (color)); return 1; } } while (0)

struct pretransformed { float x, y, z, rhw; DWORD color; };
struct textured { float x, y, z, rhw, u, v; };
struct clip { float x, y, z, w; DWORD color; };

static const DWORD vs_color[] = {
    0xfffe0101,                                     // vs_1_1
    0x00000001, 0xc00f0000, 0x90e40000,             // mov oPos, v0
    0x00000001, 0xd00f0000, 0x90e40005,             // mov oD0, v5
    0x0000ffff,
};
static const DWORD vs_reads_v7[] = {
    0xfffe0101,
    0x00000001, 0xc00f0000, 0x90e40000,             // mov oPos, v0
    0x00000001, 0xd00f0000, 0x90e40007,             // mov oD0, v7 (not declared)
    0x0000ffff,
};
static const DWORD ps_color[] = {
    0xffff0101,                                     // ps_1_1
    0x00000001, 0x800f0000, 0x90e40000,             // mov r0, v0
    0x0000ffff,
};
static const DWORD ps_constant[] = {
    0xffff0101,
    0x00000001, 0x800f0000, 0xa0e40002,             // mov r0, c2
    0x0000ffff,
};

static const DWORD vs_texcoord[] = {
    0xfffe0101,                                     // vs_1_1
    0x00000001, 0xc00f0000, 0x90e40000,             // mov oPos, v0
    0x00000001, 0xe00f0000, 0x90e40007,             // mov oT0, v7
    0x0000ffff,
};
static const DWORD ps_texture[] = {
    0xffff0101,                                     // ps_1_1
    0x00000042, 0xb00f0000,                         // tex t0
    0x00000001, 0x800f0000, 0xb0e40000,             // mov r0, t0
    0x0000ffff,
};

static int run(IDirect3D8 *d3d, HWND window, DWORD flags) {
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.EnableAutoDepthStencil = TRUE;
    parameters.AutoDepthStencilFormat = D3DFMT_D24S8;
    IDirect3DDevice8 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, flags, &parameters, &device) == D3D_OK && device != NULL);
    // Direct3D 8 writes back the back buffer count alone; the back buffer took the layer's size.
    EXPECT(parameters.BackBufferWidth == 0 && parameters.BackBufferHeight == 0 && parameters.BackBufferCount == 1);
    EXPECT(refs((IUnknown *)device) == 1);
    {
        IDirect3DSurface8 *back = NULL;
        D3DSURFACE_DESC desc;
        EXPECT(device->lpVtbl->GetBackBuffer(device, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
        EXPECT(back->lpVtbl->GetDesc(back, &desc) == D3D_OK && desc.Width == 8 && desc.Height == 4 && desc.Format == D3DFMT_X8R8G8B8);
        // A back buffer's container is the device in Direct3D 8.
        IDirect3DDevice8 *container = NULL;
        EXPECT(back->lpVtbl->GetContainer(back, &IID_IDirect3DDevice8, (void **)&container) == D3D_OK && container == device);
        container->lpVtbl->Release(container);
        back->lpVtbl->Release(back);
    }
    IDirect3D8 *parent = NULL;
    EXPECT(device->lpVtbl->GetDirect3D(device, &parent) == D3D_OK && parent == d3d);
    parent->lpVtbl->Release(parent);
    IUnknown *unknown = NULL;
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_IDirect3DDevice8, (void **)&unknown) == S_OK && unknown == (IUnknown *)device);
    unknown->lpVtbl->Release(unknown);
    D3DCAPS8 caps;
    EXPECT(device->lpVtbl->GetDeviceCaps(device, &caps) == D3D_OK && caps.VertexShaderVersion == D3DVS_VERSION(1, 1));
    DWORD value = 0;
    EXPECT(device->lpVtbl->GetRenderState(device, D3DRS_PATCHSEGMENTS, &value) == D3D_OK && value == 0x3f800000);
    EXPECT(device->lpVtbl->GetRenderState(device, D3DRS_SOFTWAREVERTEXPROCESSING, &value) == D3D_OK && value == FALSE);

    // Clear, read back whole and in part (a rectangle of the back buffer to a point of a smaller image surface).
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff102030, 1.0f, 0) == D3D_OK);
    EXPECT_PIXEL(3, 2, 0x102030);
    {
        D3DRECT right = {4, 0, 8, 4};
        EXPECT(device->lpVtbl->Clear(device, 1, &right, D3DCLEAR_TARGET, 0xff405060, 1.0f, 0) == D3D_OK);
        IDirect3DSurface8 *back = NULL, *image = NULL;
        EXPECT(device->lpVtbl->GetBackBuffer(device, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
        EXPECT(device->lpVtbl->CreateImageSurface(device, 4, 2, D3DFMT_X8R8G8B8, &image) == D3D_OK);
        RECT from = {2, 1, 6, 3};
        POINT to = {0, 0};
        EXPECT(device->lpVtbl->CopyRects(device, back, &from, 1, image, &to) == D3D_OK);
        D3DLOCKED_RECT locked;
        EXPECT(image->lpVtbl->LockRect(image, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
        const uint32_t *row = (const uint32_t *)((const uint8_t *)locked.pBits + locked.Pitch);
        EXPECT((row[1] & 0xffffff) == 0x102030 && (row[2] & 0xffffff) == 0x405060);
        EXPECT(image->lpVtbl->UnlockRect(image) == D3D_OK);
        // Formats must match; a surface does not copy to itself.
        IDirect3DSurface8 *other = NULL;
        EXPECT(device->lpVtbl->CreateImageSurface(device, 4, 2, D3DFMT_R5G6B5, &other) == D3D_OK);
        EXPECT(device->lpVtbl->CopyRects(device, image, NULL, 0, other, NULL) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->CopyRects(device, image, NULL, 0, image, NULL) == D3DERR_INVALIDCALL);
        // A surface is not a resource in Direct3D 8; its container is answered by its interface.
        EXPECT(image->lpVtbl->QueryInterface(image, &IID_IDirect3DResource8, (void **)&unknown) == E_NOINTERFACE);
        EXPECT(image->lpVtbl->QueryInterface(image, &IID_IDirect3DSurface8, (void **)&unknown) == S_OK);
        unknown->lpVtbl->Release(unknown);
        D3DSURFACE_DESC desc;
        EXPECT(other->lpVtbl->GetDesc(other, &desc) == D3D_OK && desc.Size == 4 * 2 * 2 && desc.Pool == D3DPOOL_SYSTEMMEM && desc.Width == 4);
        other->lpVtbl->Release(other);
        image->lpVtbl->Release(image);
        back->lpVtbl->Release(back);
    }

    // The fixed-function pipeline through an FVF handle: a pre-transformed red quad on the left half.
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE) == D3D_OK);
    EXPECT(device->lpVtbl->GetVertexShader(device, &value) == D3D_OK && value == (D3DFVF_XYZRHW | D3DFVF_DIFFUSE));
    struct pretransformed left[4] = {{0, 0, 0, 1, 0xffff0000}, {4, 0, 0, 1, 0xffff0000}, {0, 4, 0, 1, 0xffff0000}, {4, 4, 0, 1, 0xffff0000}};
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, left, sizeof left[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    EXPECT_PIXEL(1, 1, 0xff0000);
    EXPECT_PIXEL(6, 1, 0x405060);

    // SetIndices' base vertex index: the indices 0-3 draw vertices 4-7 (green), not 0-3 (white).
    {
        IDirect3DVertexBuffer8 *vertices = NULL;
        IDirect3DIndexBuffer8 *indices = NULL;
        EXPECT(device->lpVtbl->CreateVertexBuffer(device, 8 * sizeof(struct pretransformed), D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &vertices) == D3D_OK);
        EXPECT(device->lpVtbl->CreateIndexBuffer(device, 4 * sizeof(WORD), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &indices) == D3D_OK);
        BYTE *data = NULL;
        EXPECT(vertices->lpVtbl->Lock(vertices, 0, 0, &data, 0) == D3D_OK);
        struct pretransformed quads[8] = {{0, 0, 0, 1, 0xffffffff}, {8, 0, 0, 1, 0xffffffff}, {0, 4, 0, 1, 0xffffffff}, {8, 4, 0, 1, 0xffffffff},
            {4, 0, 0, 1, 0xff00ff00}, {8, 0, 0, 1, 0xff00ff00}, {4, 4, 0, 1, 0xff00ff00}, {8, 4, 0, 1, 0xff00ff00}};
        memcpy(data, quads, sizeof quads);
        EXPECT(vertices->lpVtbl->Unlock(vertices) == D3D_OK);
        EXPECT(indices->lpVtbl->Lock(indices, 0, 0, &data, 0) == D3D_OK);
        WORD strip[4] = {0, 1, 2, 3};
        memcpy(data, strip, sizeof strip);
        EXPECT(indices->lpVtbl->Unlock(indices) == D3D_OK);
        IUnknown *resource = NULL;
        EXPECT(vertices->lpVtbl->QueryInterface(vertices, &IID_IDirect3DResource8, (void **)&resource) == S_OK);
        resource->lpVtbl->Release(resource);
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, vertices, sizeof(struct pretransformed)) == D3D_OK);
        EXPECT(device->lpVtbl->SetIndices(device, indices, 4) == D3D_OK);
        IDirect3DIndexBuffer8 *got = NULL;
        UINT base = 0;
        EXPECT(device->lpVtbl->GetIndices(device, &got, &base) == D3D_OK && got == indices && base == 4);
        got->lpVtbl->Release(got);
        EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
        EXPECT(device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLESTRIP, 0, 4, 0, 2) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        EXPECT_PIXEL(6, 2, 0x00ff00);
        EXPECT_PIXEL(1, 1, 0xff0000);
        EXPECT(device->lpVtbl->SetIndices(device, NULL, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, NULL, 0) == D3D_OK);
        indices->lpVtbl->Release(indices);
        vertices->lpVtbl->Release(vertices);
    }

    // A texture sampled with Direct3D 8's sampler stage states (MAGFILTER is the stage's sampler's).
    {
        IDirect3DTexture8 *texture = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture) == D3D_OK);
        D3DSURFACE_DESC desc;
        EXPECT(texture->lpVtbl->GetLevelDesc(texture, 0, &desc) == D3D_OK && desc.Size == 16 && desc.Width == 2 && desc.Format == D3DFMT_A8R8G8B8);
        D3DLOCKED_RECT locked;
        EXPECT(texture->lpVtbl->LockRect(texture, 0, &locked, NULL, 0) == D3D_OK);
        ((uint32_t *)locked.pBits)[0] = 0xff0000ff;
        ((uint32_t *)locked.pBits)[1] = 0xff00ffff;
        ((uint32_t *)((uint8_t *)locked.pBits + locked.Pitch))[0] = 0xffff00ff;
        ((uint32_t *)((uint8_t *)locked.pBits + locked.Pitch))[1] = 0xffffff00;
        EXPECT(texture->lpVtbl->UnlockRect(texture, 0) == D3D_OK);
        IDirect3DSurface8 *level = NULL;
        EXPECT(texture->lpVtbl->GetSurfaceLevel(texture, 0, &level) == D3D_OK);
        IDirect3DTexture8 *container = NULL;
        EXPECT(level->lpVtbl->GetContainer(level, &IID_IDirect3DTexture8, (void **)&container) == D3D_OK && container == texture);
        container->lpVtbl->Release(container);
        level->lpVtbl->Release(level);
        IUnknown *base = NULL;
        EXPECT(texture->lpVtbl->QueryInterface(texture, &IID_IDirect3DBaseTexture8, (void **)&base) == S_OK);
        base->lpVtbl->Release(base);
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture8 *)texture) == D3D_OK);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_MAGFILTER, D3DTEXF_POINT) == D3D_OK);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_MINFILTER, D3DTEXF_POINT) == D3D_OK);
        EXPECT(device->lpVtbl->GetTextureStageState(device, 0, D3DTSS_MAGFILTER, &value) == D3D_OK && value == D3DTEXF_POINT);
        EXPECT(device->lpVtbl->SetVertexShader(device, D3DFVF_XYZRHW | D3DFVF_TEX1) == D3D_OK);
        struct textured quad[4] = {{0, 0, 0, 1, 0, 0}, {8, 0, 0, 1, 1, 0}, {0, 4, 0, 1, 0, 1}, {8, 4, 0, 1, 1, 1}};
        EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        EXPECT_PIXEL(1, 0, 0x0000ff);
        EXPECT_PIXEL(6, 0, 0x00ffff);
        EXPECT_PIXEL(1, 3, 0xff00ff);
        EXPECT_PIXEL(6, 3, 0xffff00);
        // u from 0 to 2: wrapped (the default), x = 4 reads texel 0 again; clamped through D3DTSS_ADDRESSU, texel 1.
        struct textured twice[4] = {{0, 0, 0, 1, 0, 0}, {8, 0, 0, 1, 2, 0}, {0, 4, 0, 1, 0, 1}, {8, 4, 0, 1, 2, 1}};
        EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, twice, sizeof twice[0]) == D3D_OK);
        EXPECT_PIXEL(4, 0, 0x0000ff);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP) == D3D_OK);
        EXPECT(device->lpVtbl->GetTextureStageState(device, 0, D3DTSS_ADDRESSU, &value) == D3D_OK && value == D3DTADDRESS_CLAMP);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, twice, sizeof twice[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        EXPECT_PIXEL(4, 0, 0x00ffff);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_MODULATE) == D3D_OK);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE) == D3D_OK);
        texture->lpVtbl->Release(texture);
    }

    // ZBIAS is kept as given (and taken as a depth bias).
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZBIAS, 4) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderState(device, D3DRS_ZBIAS, &value) == D3D_OK && value == 4);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZBIAS, 0) == D3D_OK);

    // Shader handles: a vs_1_1 function without dcl reads its registers by the declaration (v5 is DIFFUSE).
    DWORD declaration[] = {D3DVSD_STREAM(0), D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT4), D3DVSD_REG(D3DVSDE_DIFFUSE, D3DVSDT_D3DCOLOR),
        D3DVSD_CONST(2, 1), 0x3f800000, 0x3f000000, 0, 0x3f800000, D3DVSD_END()};
    DWORD vs = 0, ps = 0, ps2 = 0;
    EXPECT(device->lpVtbl->CreateVertexShader(device, declaration, vs_reads_v7, &vs, 0) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->CreateVertexShader(device, declaration, vs_color, &vs, 0) == D3D_OK && (vs & 1) != 0);
    EXPECT(device->lpVtbl->GetVertexShader(device, &value) == D3D_OK && value == (D3DFVF_XYZRHW | D3DFVF_TEX1));
    DWORD size = 0;
    EXPECT(device->lpVtbl->GetVertexShaderDeclaration(device, vs, NULL, &size) == D3D_OK && size == sizeof declaration);
    EXPECT(device->lpVtbl->GetVertexShaderFunction(device, vs, NULL, &size) == D3D_OK && size == sizeof vs_color);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_color, &ps) == D3D_OK && ps != 0);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_constant, &ps2) == D3D_OK && ps2 != 0 && ps2 != ps);
    EXPECT(device->lpVtbl->SetVertexShader(device, vs) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps) == D3D_OK);
    struct clip top[4] = {{-1, 1, 0.5f, 1, 0xff0000ff}, {1, 1, 0.5f, 1, 0xff0000ff}, {-1, 0, 0.5f, 1, 0xff0000ff}, {1, 0, 0.5f, 1, 0xff0000ff}};
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, top, sizeof top[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    EXPECT_PIXEL(1, 0, 0x0000ff);
    EXPECT_PIXEL(6, 3, 0xffff00);
    // The declaration's CONSTMEM loaded c2 at SetVertexShader; the pixel shader's c2 is its own.
    float c2[4] = {0};
    EXPECT(device->lpVtbl->GetVertexShaderConstant(device, 2, c2, 1) == D3D_OK && c2[0] == 1.0f && c2[1] == 0.5f && c2[3] == 1.0f);
    float green[4] = {0, 1, 0, 1};
    EXPECT(device->lpVtbl->SetPixelShaderConstant(device, 2, green, 1) == D3D_OK);

    // State block tokens hold the handles: a block captured now restores vs and ps after others are set.
    DWORD token = 0, recorded = 0;
    EXPECT(device->lpVtbl->CreateStateBlock(device, D3DSBT_ALL, &token) == D3D_OK && token != 0);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps2) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE) == D3D_OK);
    EXPECT(device->lpVtbl->ApplyStateBlock(device, token) == D3D_OK);
    EXPECT(device->lpVtbl->GetVertexShader(device, &value) == D3D_OK && value == vs);
    EXPECT(device->lpVtbl->GetPixelShader(device, &value) == D3D_OK && value == ps);
    // A recorded block holds what was set while recording, and sets nothing until applied.
    EXPECT(device->lpVtbl->BeginStateBlock(device) == D3D_OK);
    EXPECT(device->lpVtbl->SetPixelShader(device, ps2) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZBIAS, 2) == D3D_OK);
    EXPECT(device->lpVtbl->EndStateBlock(device, &recorded) == D3D_OK && recorded != 0 && recorded != token);
    EXPECT(device->lpVtbl->GetPixelShader(device, &value) == D3D_OK && value == ps);
    EXPECT(device->lpVtbl->ApplyStateBlock(device, recorded) == D3D_OK);
    EXPECT(device->lpVtbl->GetPixelShader(device, &value) == D3D_OK && value == ps2);
    EXPECT(device->lpVtbl->GetRenderState(device, D3DRS_ZBIAS, &value) == D3D_OK && value == 2);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, top, sizeof top[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    EXPECT_PIXEL(1, 0, 0x00ff00);
    EXPECT(device->lpVtbl->DeleteStateBlock(device, recorded) == D3D_OK);
    EXPECT(device->lpVtbl->DeleteStateBlock(device, recorded) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->ApplyStateBlock(device, recorded) == D3DERR_INVALIDCALL);

    // A declaration without a function is the fixed-function pipeline's, reading v5 as the diffuse colour: an
    // untransformed magenta quad (identity matrices) on the bottom half, without a pixel shader.
    {
        DWORD fixed_declaration[] = {D3DVSD_STREAM(0), D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT3),
            D3DVSD_REG(D3DVSDE_DIFFUSE, D3DVSDT_D3DCOLOR), D3DVSD_END()};
        DWORD fixed = 0;
        EXPECT(device->lpVtbl->CreateVertexShader(device, fixed_declaration, NULL, &fixed, 0) == D3D_OK && (fixed & 1) != 0);
        EXPECT(device->lpVtbl->GetVertexShaderFunction(device, fixed, NULL, &size) == D3D_OK && size == 0);
        DWORD old_vs = 0, old_ps = 0;
        EXPECT(device->lpVtbl->GetVertexShader(device, &old_vs) == D3D_OK && device->lpVtbl->GetPixelShader(device, &old_ps) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexShader(device, fixed) == D3D_OK);
        EXPECT(device->lpVtbl->SetPixelShader(device, 0) == D3D_OK);
        struct { float x, y, z; DWORD color; } bottom[4] = {{-1, 0, 0.5f, 0xffff00ff}, {1, 0, 0.5f, 0xffff00ff}, {-1, -1, 0.5f, 0xffff00ff},
            {1, -1, 0.5f, 0xffff00ff}};
        EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, bottom, sizeof bottom[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        EXPECT_PIXEL(5, 3, 0xff00ff);
        EXPECT(device->lpVtbl->SetVertexShader(device, old_vs) == D3D_OK && device->lpVtbl->SetPixelShader(device, old_ps) == D3D_OK);
        EXPECT(device->lpVtbl->DeleteVertexShader(device, fixed) == D3D_OK);
    }

    // A ps_1_1 shader's stage projection (D3DTTFF_PROJECTED), changed alone between two draws of the same shader and
    // texture: texture coordinates (2u, 2v, 0, 2) read texel 1 at x = 2 clamped, texel 0 divided by w.
    {
        DWORD projected_declaration[] = {D3DVSD_STREAM(0), D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT4),
            D3DVSD_REG(D3DVSDE_TEXCOORD0, D3DVSDT_FLOAT4), D3DVSD_END()};
        DWORD pvs = 0, pps = 0, old_vs = 0, old_ps = 0;
        EXPECT(device->lpVtbl->GetVertexShader(device, &old_vs) == D3D_OK && device->lpVtbl->GetPixelShader(device, &old_ps) == D3D_OK);
        EXPECT(device->lpVtbl->CreateVertexShader(device, projected_declaration, vs_texcoord, &pvs, 0) == D3D_OK);
        EXPECT(device->lpVtbl->CreatePixelShader(device, ps_texture, &pps) == D3D_OK);
        IDirect3DTexture8 *texture = NULL;
        EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture) == D3D_OK);
        D3DLOCKED_RECT locked;
        EXPECT(texture->lpVtbl->LockRect(texture, 0, &locked, NULL, 0) == D3D_OK);
        ((uint32_t *)locked.pBits)[0] = 0xff102030;
        ((uint32_t *)locked.pBits)[1] = 0xff405060;
        ((uint32_t *)((uint8_t *)locked.pBits + locked.Pitch))[0] = 0xff708090;
        ((uint32_t *)((uint8_t *)locked.pBits + locked.Pitch))[1] = 0xffa0b0c0;
        EXPECT(texture->lpVtbl->UnlockRect(texture, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture8 *)texture) == D3D_OK);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP) == D3D_OK);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexShader(device, pvs) == D3D_OK);
        EXPECT(device->lpVtbl->SetPixelShader(device, pps) == D3D_OK);
        struct { float x, y, z, w, u, v, r, q; } full[4] = {{-1, 1, 0.5f, 1, 0, 0, 0, 2}, {1, 1, 0.5f, 1, 2, 0, 0, 2},
            {-1, -1, 0.5f, 1, 0, 2, 0, 2}, {1, -1, 0.5f, 1, 2, 2, 0, 2}};
        EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, full, sizeof full[0]) == D3D_OK);
        EXPECT_PIXEL(2, 0, 0x405060);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT4 | D3DTTFF_PROJECTED) == D3D_OK);
        EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, full, sizeof full[0]) == D3D_OK);
        EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
        EXPECT_PIXEL(2, 0, 0x102030);
        EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexShader(device, old_vs) == D3D_OK && device->lpVtbl->SetPixelShader(device, old_ps) == D3D_OK);
        EXPECT(device->lpVtbl->DeleteVertexShader(device, pvs) == D3D_OK && device->lpVtbl->DeletePixelShader(device, pps) == D3D_OK);
        texture->lpVtbl->Release(texture);
    }

    // ProcessVertices into the destination's FVF: fixed function's screen positions (the 8 x 4 viewport) and colours.
    {
        DWORD old_vs = 0;
        EXPECT(device->lpVtbl->GetVertexShader(device, &old_vs) == D3D_OK);
        D3DMATRIX identity;
        memset(&identity, 0, sizeof identity);
        identity._11 = 1; identity._22 = 1; identity._33 = 1; identity._44 = 1;
        EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLD, &identity) == D3D_OK);
        EXPECT(device->lpVtbl->SetTransform(device, D3DTS_VIEW, &identity) == D3D_OK);
        EXPECT(device->lpVtbl->SetTransform(device, D3DTS_PROJECTION, &identity) == D3D_OK);
        D3DVIEWPORT8 whole = {0, 0, 8, 4, 0, 1};
        EXPECT(device->lpVtbl->SetViewport(device, &whole) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexShader(device, D3DFVF_XYZ | D3DFVF_DIFFUSE) == D3D_OK);
        struct { float x, y, z; DWORD color; } points[2] = {{-1, 1, 0.25f, 0xff102030}, {0.5f, -0.5f, 0.5f, 0x80405060}};
        struct { float x, y, z, rhw; DWORD color; } *out = NULL;
        IDirect3DVertexBuffer8 *from = NULL, *to = NULL;
        BYTE *bytes = NULL;
        EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof points, 0, D3DFVF_XYZ | D3DFVF_DIFFUSE, D3DPOOL_MANAGED, &from) == D3D_OK);
        EXPECT(from->lpVtbl->Lock(from, 0, 0, &bytes, 0) == D3D_OK);
        memcpy(bytes, points, sizeof points);
        EXPECT(from->lpVtbl->Unlock(from) == D3D_OK);
        EXPECT(device->lpVtbl->CreateVertexBuffer(device, 2 * sizeof *out, 0, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, D3DPOOL_SYSTEMMEM, &to) == D3D_OK);
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, from, sizeof points[0]) == D3D_OK);
        EXPECT(device->lpVtbl->ProcessVertices(device, 0, 0, 2, to, 0) == D3D_OK);
        EXPECT(to->lpVtbl->Lock(to, 0, 0, &bytes, D3DLOCK_READONLY) == D3D_OK);
        out = (void *)bytes;
        EXPECT(out[0].x == 0 && out[0].y == 0 && out[0].z == 0.25f && out[0].rhw == 1 && out[0].color == 0xff102030);
        EXPECT(out[1].x == 6 && out[1].y == 3 && out[1].z == 0.5f && out[1].rhw == 1 && out[1].color == 0x80405060);
        EXPECT(to->lpVtbl->Unlock(to) == D3D_OK);
        EXPECT(device->lpVtbl->ProcessVertices(device, 0, 1, 2, to, 0) == D3DERR_INVALIDCALL);
        EXPECT(device->lpVtbl->SetStreamSource(device, 0, NULL, 0) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, TRUE) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexShader(device, old_vs) == D3D_OK);
        to->lpVtbl->Release(to);
        from->lpVtbl->Release(from);
    }

    // Deleting a bound shader unbinds it; a second delete fails.
    EXPECT(device->lpVtbl->DeletePixelShader(device, ps2) == D3D_OK);
    EXPECT(device->lpVtbl->GetPixelShader(device, &value) == D3D_OK && value == 0);
    EXPECT(device->lpVtbl->DeletePixelShader(device, ps2) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->DeleteVertexShader(device, vs) == D3D_OK);
    EXPECT(device->lpVtbl->GetVertexShader(device, &value) == D3D_OK && value == 0);
    EXPECT(device->lpVtbl->DeleteVertexShader(device, vs) == D3DERR_INVALIDCALL);

    // Present, then release: the pixel shader and the state block left are the device's, and do not hold it.
    EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->Release(device) == 0);
    return 0;
}

int main(void) {
    void *layer = layer_metal(8, 4);
    HWND window = NULL;
    EXPECT(tezhip_d3d8_window_from_layer(layer, &window) == S_OK && window != NULL);
    EXPECT(Direct3DCreate8(32) == NULL);
    IDirect3D8 *d3d = Direct3DCreate8(D3D_SDK_VERSION);
    EXPECT(d3d != NULL);
    IUnknown *unknown = NULL;
    EXPECT(d3d->lpVtbl->QueryInterface(d3d, &IID_IDirect3D8, (void **)&unknown) == S_OK && unknown == (IUnknown *)d3d);
    unknown->lpVtbl->Release(unknown);
    EXPECT(d3d->lpVtbl->GetAdapterCount(d3d) == 1);
    D3DADAPTER_IDENTIFIER8 identifier;
    EXPECT(d3d->lpVtbl->GetAdapterIdentifier(d3d, 0, 0, &identifier) == D3D_OK && GPU_VENDOR(identifier.VendorId));
    EXPECT(strncmp(identifier.Description, "Tezhip ", 6) == 0);
    D3DCAPS8 caps;
    EXPECT(d3d->lpVtbl->GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps) == D3D_OK);
    EXPECT(caps.VertexShaderVersion == D3DVS_VERSION(1, 1) && caps.PixelShaderVersion == D3DPS_VERSION(1, 4));
    EXPECT((caps.RasterCaps & D3DPRASTERCAPS_ZBIAS) != 0 && (caps.Caps2 & D3DCAPS2_CANRENDERWINDOWED) != 0);
    EXPECT(caps.MaxVertexShaderConst >= 96 && caps.MaxSimultaneousTextures >= 4);
    // Modes are the embedder's outputs' (none described here, but for the desktop's current mode).
    D3DDISPLAYMODE mode;
    if (d3d->lpVtbl->GetAdapterModeCount(d3d, 0) > 0)
        EXPECT(d3d->lpVtbl->EnumAdapterModes(d3d, 0, 0, &mode) == D3D_OK && mode.Format == D3DFMT_X8R8G8B8);
    EXPECT(d3d->lpVtbl->EnumAdapterModes(d3d, 0, 1000, &mode) == D3DERR_INVALIDCALL);
    EXPECT(d3d->lpVtbl->CheckDeviceMultiSampleType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE, D3DMULTISAMPLE_NONE) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT1) == D3D_OK);
    if (run(d3d, window, D3DCREATE_HARDWARE_VERTEXPROCESSING)) return 1;
    if (run(d3d, window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED)) return 1;
    EXPECT(d3d->lpVtbl->Release(d3d) == 0);
    EXPECT(tezhip_d3d8_window_release(window) == S_OK);
    layer_release(layer);
    printf("d3d8 device: ok\n");
    return 0;
}
