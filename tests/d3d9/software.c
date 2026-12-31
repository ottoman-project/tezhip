// Tezhip's Direct3D 9 software vertex processing: SOFTWARE and MIXED devices take vertex float
// constants c0-c8191 (a SOFTWARE device's caps say 8192, a MIXED device's 256), shaders naming c256 are made on them
// and draw in software mode alone, refused in hardware mode, and relative addressing reaches c256 in software mode.
// SetSoftwareVertexProcessing switches a MIXED device; a HARDWARE device refuses TRUE, a SOFTWARE one FALSE.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

// vs_2_0: dcl_position v0; def c256, 1, 1, 1, 1; mov oD0, c256; mov oPos, v0.
static const DWORD named_256[] = {0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000, 0x05000051, 0xa00f0100, 0x3f800000, 0x3f800000,
    0x3f800000, 0x3f800000, 0x02000001, 0xd00f0000, 0xa0e40100, 0x02000001, 0xc00f0000, 0x90e40000, 0x0000ffff};
// vs_2_0: dcl_position v0; def c1, 1, 1, 1, 1; mova a0.x, c0.x; mov oD0, c[a0.x]; mov oD0.z, c1; mov oPos, v0.
static const DWORD relative[] = {0xfffe0200, 0x0200001f, 0x80000000, 0x900f0000, 0x05000051, 0xa00f0001, 0x3f800000, 0x3f800000,
    0x3f800000, 0x3f800000, 0x0200002e, 0xb0010000, 0xa0000000, 0x03000001, 0xd00f0000, 0xa0e42000, 0xb0000000, 0x02000001,
    0xd0040000, 0xa0e40001, 0x02000001, 0xc00f0000, 0x90e40000, 0x0000ffff};

struct vertex { float x, y, z; DWORD color; };
static const struct vertex quad[4] = {{-1, -1, 0, 0xffff0000}, {-1, 1, 0, 0xffff0000}, {1, -1, 0, 0xffff0000}, {1, 1, 0, 0xffff0000}};

static IDirect3DDevice9 *make(IDirect3D9 *d3d, HWND window, DWORD flags) {
    D3DPRESENT_PARAMETERS p;
    memset(&p, 0, sizeof p);
    p.Windowed = TRUE;
    p.SwapEffect = D3DSWAPEFFECT_DISCARD;
    p.hDeviceWindow = window;
    p.BackBufferWidth = 8;
    p.BackBufferHeight = 8;
    p.BackBufferFormat = D3DFMT_X8R8G8B8;
    IDirect3DDevice9 *device = NULL;
    if (d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, flags, &p, &device) != D3D_OK) return NULL;
    return device;
}

// A quad drawn with `shader` (`times` draws, the last's hr in `drawn`), and the back buffer's pixel (2, 2) as
// 0x00RRGGBB.
static int draw_times(IDirect3DDevice9 *device, IDirect3DVertexShader9 *shader, int times, HRESULT *drawn, DWORD *pixel);
static int draw(IDirect3DDevice9 *device, IDirect3DVertexShader9 *shader, HRESULT *drawn, DWORD *pixel) {
    return draw_times(device, shader, 1, drawn, pixel);
}
static int draw_times(IDirect3DDevice9 *device, IDirect3DVertexShader9 *shader, int times, HRESULT *drawn, DWORD *pixel) {
    static const D3DVERTEXELEMENT9 elements[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
        {0, 12, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0}, D3DDECL_END()};
    IDirect3DVertexDeclaration9 *declaration = NULL;
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    D3DLOCKED_RECT read;
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, elements, &declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, declaration) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexShader(device, shader) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1.0f, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    for (int k = 0; k < times; k++) *drawn = device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, 8, 8, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    EXPECT(copy->lpVtbl->LockRect(copy, &read, NULL, D3DLOCK_READONLY) == D3D_OK);
    *pixel = ((DWORD *)((uint8_t *)read.pBits + 2 * read.Pitch))[2] & 0xffffff;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    EXPECT(device->lpVtbl->SetVertexShader(device, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->SetVertexDeclaration(device, NULL) == D3D_OK);
    declaration->lpVtbl->Release(declaration);
    return 0;
}

// Indices written past the range their lock names are drawn, as Windows draws them (it uploads the whole of a DEFAULT buffer; FTEQW locks
// half of each batch's bytes): a red quad drawn first, so the buffer's first copy is behind, then a green one whose lock names three of
// its six indices, both of its triangles read back.
static int short_lock(IDirect3DDevice9 *device, DWORD usage) {
    static const struct vertex corners[8] = {{-1, -1, 0, 0xffff0000}, {-1, 1, 0, 0xffff0000}, {1, 1, 0, 0xffff0000}, {1, -1, 0, 0xffff0000},
        {-1, -1, 0, 0xff00ff00}, {-1, 1, 0, 0xff00ff00}, {1, 1, 0, 0xff00ff00}, {1, -1, 0, 0xff00ff00}};
    static const WORD red[6] = {0, 1, 2, 2, 3, 0}, green[6] = {4, 5, 6, 6, 7, 4};
    int ring = (usage & D3DUSAGE_DYNAMIC) != 0;
    IDirect3DVertexBuffer9 *vertices = NULL;
    IDirect3DIndexBuffer9 *indices = NULL;
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    D3DLOCKED_RECT read;
    void *data = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof corners, 0, D3DFVF_XYZ | D3DFVF_DIFFUSE, D3DPOOL_DEFAULT, &vertices, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->CreateIndexBuffer(device, 1 << 18, usage, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &indices, NULL) == D3D_OK);
    EXPECT(vertices->lpVtbl->Lock(vertices, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, corners, sizeof corners);
    EXPECT(vertices->lpVtbl->Unlock(vertices) == D3D_OK);
    EXPECT(indices->lpVtbl->Lock(indices, 0, sizeof red, &data, ring ? D3DLOCK_DISCARD : 0) == D3D_OK);
    memcpy(data, red, sizeof red);
    EXPECT(indices->lpVtbl->Unlock(indices) == D3D_OK);
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_DIFFUSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, vertices, 0, sizeof corners[0]) == D3D_OK);
    EXPECT(device->lpVtbl->SetIndices(device, indices) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1.0f, 0) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, 0, 0, 8, 0, 2) == D3D_OK);
    // The GPU is done with the buffer: a lock while it still reads would replace the whole storage.
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, 8, 8, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    EXPECT(copy->lpVtbl->LockRect(copy, &read, NULL, D3DLOCK_READONLY) == D3D_OK && copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    UINT first = ring ? 6 : 0;
    EXPECT(indices->lpVtbl->Lock(indices, first * 2, sizeof green / 2, &data, ring ? D3DLOCK_NOOVERWRITE : 0) == D3D_OK);
    memcpy(data, green, sizeof green);
    EXPECT(indices->lpVtbl->Unlock(indices) == D3D_OK);
    EXPECT(device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, 0, 0, 8, first, 2) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    EXPECT(copy->lpVtbl->LockRect(copy, &read, NULL, D3DLOCK_READONLY) == D3D_OK);
    DWORD upper = ((DWORD *)((uint8_t *)read.pBits + 1 * read.Pitch))[3] & 0xffffff, lower = ((DWORD *)((uint8_t *)read.pBits + 6 * read.Pitch))[4] & 0xffffff;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    EXPECT(upper == 0x00ff00 && lower == 0x00ff00);
    EXPECT(device->lpVtbl->SetStreamSource(device, 0, NULL, 0, 0) == D3D_OK);
    EXPECT(device->lpVtbl->SetIndices(device, NULL) == D3D_OK);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
    indices->lpVtbl->Release(indices);
    vertices->lpVtbl->Release(vertices);
    return 0;
}

int main(void) {
    void *layer = layer_metal(8, 8);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    const float c[4] = {1, 2, 3, 4};
    D3DCAPS9 caps;
    HRESULT drawn = 0;
    DWORD pixel = 0;

    // A HARDWARE device: c0-c255, no software shader, no software mode.
    IDirect3DDevice9 *hardware = make(d3d, window, D3DCREATE_HARDWARE_VERTEXPROCESSING);
    EXPECT(hardware != NULL);
    // Programs ask for a HARDWARE device where the caps say it transforms and lights.
    EXPECT(hardware->lpVtbl->GetDeviceCaps(hardware, &caps) == D3D_OK && (caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0);
    if (short_lock(hardware, 0) || short_lock(hardware, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY)) return 1;
    IDirect3DVertexShader9 *refused = NULL;
    EXPECT(hardware->lpVtbl->SetVertexShaderConstantF(hardware, 256, c, 1) == D3DERR_INVALIDCALL);
    EXPECT(hardware->lpVtbl->CreateVertexShader(hardware, named_256, &refused) == D3DERR_INVALIDCALL);
    EXPECT(hardware->lpVtbl->SetSoftwareVertexProcessing(hardware, TRUE) == D3DERR_INVALIDCALL);
    EXPECT(hardware->lpVtbl->GetSoftwareVertexProcessing(hardware) == FALSE);
    EXPECT(hardware->lpVtbl->Release(hardware) == 0);

    // A MIXED device: the hardware's caps, c0-c8191 in either mode.
    IDirect3DDevice9 *mixed = make(d3d, window, D3DCREATE_MIXED_VERTEXPROCESSING);
    EXPECT(mixed != NULL);
    EXPECT(mixed->lpVtbl->GetDeviceCaps(mixed, &caps) == D3D_OK && caps.MaxVertexShaderConst == 256);
    EXPECT(mixed->lpVtbl->GetSoftwareVertexProcessing(mixed) == FALSE);
    EXPECT(mixed->lpVtbl->SetVertexShaderConstantF(mixed, 8191, c, 1) == D3D_OK);
    EXPECT(mixed->lpVtbl->SetVertexShaderConstantF(mixed, 8192, c, 1) == D3DERR_INVALIDCALL);
    IDirect3DVertexShader9 *software = NULL, *addressed = NULL;
    EXPECT(mixed->lpVtbl->CreateVertexShader(mixed, named_256, &software) == D3D_OK);
    EXPECT(mixed->lpVtbl->CreateVertexShader(mixed, relative, &addressed) == D3D_OK);
    // The shader naming c256: refused in hardware mode (nothing drawn), white (its def) in software mode.
    if (draw(mixed, software, &drawn, &pixel)) return 1;
    EXPECT(drawn == D3DERR_INVALIDCALL && pixel == 0x000000);
    // A second draw after the refusal draws, ignoring the shader (the vertices' red), as Windows draws it.
    if (draw_times(mixed, software, 2, &drawn, &pixel)) return 1;
    EXPECT(drawn == D3D_OK && pixel == 0xff0000);
    EXPECT(mixed->lpVtbl->SetSoftwareVertexProcessing(mixed, TRUE) == D3D_OK);
    EXPECT(mixed->lpVtbl->GetSoftwareVertexProcessing(mixed) == TRUE);
    if (draw(mixed, software, &drawn, &pixel)) return 1;
    EXPECT(drawn == D3D_OK && pixel == 0xffffff);
    // Relative addressing reaches c256 in software mode: c[a0.x] with a0.x = 256 is (0, 1, 0, 1), z set to 1: cyan.
    const float index[4] = {256, 0, 0, 0}, green[4] = {0, 1, 0, 1};
    EXPECT(mixed->lpVtbl->SetVertexShaderConstantF(mixed, 0, index, 1) == D3D_OK);
    EXPECT(mixed->lpVtbl->SetVertexShaderConstantF(mixed, 256, green, 1) == D3D_OK);
    if (draw(mixed, addressed, &drawn, &pixel)) return 1;
    EXPECT(drawn == D3D_OK && pixel == 0x00ffff);
    float read_back[4] = {0, 0, 0, 0};
    EXPECT(mixed->lpVtbl->GetVertexShaderConstantF(mixed, 256, read_back, 1) == D3D_OK && read_back[1] == 1);
    // Back in hardware mode, the relative shader still draws (c[256] is Windows' undefined there).
    EXPECT(mixed->lpVtbl->SetSoftwareVertexProcessing(mixed, FALSE) == D3D_OK);
    if (draw(mixed, addressed, &drawn, &pixel)) return 1;
    EXPECT(drawn == D3D_OK);
    software->lpVtbl->Release(software);
    addressed->lpVtbl->Release(addressed);
    EXPECT(mixed->lpVtbl->Release(mixed) == 0);

    // A SOFTWARE device: its caps say 8192, it is always in software mode.
    IDirect3DDevice9 *swvp = make(d3d, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING);
    EXPECT(swvp != NULL);
    EXPECT(swvp->lpVtbl->GetDeviceCaps(swvp, &caps) == D3D_OK && caps.MaxVertexShaderConst == 8192);
    EXPECT(swvp->lpVtbl->GetSoftwareVertexProcessing(swvp) == TRUE);
    EXPECT(swvp->lpVtbl->SetSoftwareVertexProcessing(swvp, FALSE) == D3DERR_INVALIDCALL);
    EXPECT(swvp->lpVtbl->CreateVertexShader(swvp, named_256, &software) == D3D_OK);
    if (draw(swvp, software, &drawn, &pixel)) return 1;
    EXPECT(drawn == D3D_OK && pixel == 0xffffff);
    software->lpVtbl->Release(software);
    if (short_lock(swvp, 0) || short_lock(swvp, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY)) return 1;
    // State blocks hold rows past 255: an ALL block all of them, a recorded block those it recorded (and Capture
    // takes those again).
    {
        const float a[4] = {1, 2, 3, 4}, b[4] = {5, 6, 7, 8}, c[4] = {9, 10, 11, 12}, d[4] = {13, 14, 15, 16}, zero[4] = {0, 0, 0, 0};
        float got[4];
        EXPECT(swvp->lpVtbl->SetVertexShaderConstantF(swvp, 300, a, 1) == D3D_OK);
        EXPECT(swvp->lpVtbl->SetVertexShaderConstantF(swvp, 8191, b, 1) == D3D_OK);
        IDirect3DStateBlock9 *all = NULL, *recorded = NULL;
        EXPECT(swvp->lpVtbl->CreateStateBlock(swvp, D3DSBT_ALL, &all) == D3D_OK);
        EXPECT(swvp->lpVtbl->SetVertexShaderConstantF(swvp, 300, zero, 1) == D3D_OK);
        EXPECT(swvp->lpVtbl->SetVertexShaderConstantF(swvp, 8191, zero, 1) == D3D_OK);
        EXPECT(all->lpVtbl->Apply(all) == D3D_OK);
        EXPECT(swvp->lpVtbl->GetVertexShaderConstantF(swvp, 300, got, 1) == D3D_OK && memcmp(got, a, sizeof got) == 0);
        EXPECT(swvp->lpVtbl->GetVertexShaderConstantF(swvp, 8191, got, 1) == D3D_OK && memcmp(got, b, sizeof got) == 0);
        EXPECT(swvp->lpVtbl->BeginStateBlock(swvp) == D3D_OK);
        EXPECT(swvp->lpVtbl->SetVertexShaderConstantF(swvp, 4000, c, 1) == D3D_OK);
        EXPECT(swvp->lpVtbl->EndStateBlock(swvp, &recorded) == D3D_OK);
        EXPECT(swvp->lpVtbl->GetVertexShaderConstantF(swvp, 4000, got, 1) == D3D_OK && memcmp(got, zero, sizeof got) == 0);
        EXPECT(swvp->lpVtbl->SetVertexShaderConstantF(swvp, 300, d, 1) == D3D_OK);
        EXPECT(recorded->lpVtbl->Apply(recorded) == D3D_OK);
        EXPECT(swvp->lpVtbl->GetVertexShaderConstantF(swvp, 4000, got, 1) == D3D_OK && memcmp(got, c, sizeof got) == 0);
        EXPECT(swvp->lpVtbl->GetVertexShaderConstantF(swvp, 300, got, 1) == D3D_OK && memcmp(got, d, sizeof got) == 0);
        EXPECT(swvp->lpVtbl->SetVertexShaderConstantF(swvp, 4000, d, 1) == D3D_OK);
        EXPECT(recorded->lpVtbl->Capture(recorded) == D3D_OK);
        EXPECT(swvp->lpVtbl->SetVertexShaderConstantF(swvp, 4000, zero, 1) == D3D_OK);
        EXPECT(recorded->lpVtbl->Apply(recorded) == D3D_OK);
        EXPECT(swvp->lpVtbl->GetVertexShaderConstantF(swvp, 4000, got, 1) == D3D_OK && memcmp(got, d, sizeof got) == 0);
        recorded->lpVtbl->Release(recorded);
        all->lpVtbl->Release(all);
    }
    EXPECT(swvp->lpVtbl->Release(swvp) == 0);

    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 software vertex processing: ok\n");
    return 0;
}
