// Tezhip's Direct3D 9 state blocks: CreateStateBlock of all, pixel and vertex states, Capture and
// Apply; BeginStateBlock and EndStateBlock recording without setting the device, the recorded block applying only what
// was set; textures, shaders, constants, transforms and lights held by blocks; a draw seeing an applied block's states;
// and the calls' refusals.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define SIZE 4

static ULONG refs(IUnknown *object) { object->lpVtbl->AddRef(object); return object->lpVtbl->Release(object); }

static DWORD render(IDirect3DDevice9 *device, D3DRENDERSTATETYPE state) {
    DWORD value = 0xdeadbeef;
    device->lpVtbl->GetRenderState(device, state, &value);
    return value;
}

static int pixel_of(IDirect3DDevice9 *device, uint32_t *pixel) {
    IDirect3DSurface9 *back = NULL, *copy = NULL;
    EXPECT(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->GetRenderTargetData(device, back, copy) == D3D_OK);
    D3DLOCKED_RECT locked;
    EXPECT(copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    *pixel = ((const uint32_t *)((const uint8_t *)locked.pBits + locked.Pitch))[1] & 0x00ffffffu;
    EXPECT(copy->lpVtbl->UnlockRect(copy) == D3D_OK);
    copy->lpVtbl->Release(copy);
    back->lpVtbl->Release(back);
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

    // A block of all state captures at creation; Apply restores it; Capture takes the state again.
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_GREATER) == D3D_OK);
    IDirect3DStateBlock9 *all = NULL;
    EXPECT(device->lpVtbl->CreateStateBlock(device, (D3DSTATEBLOCKTYPE)0, &all) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->CreateStateBlock(device, D3DSBT_ALL, &all) == D3D_OK && all != NULL);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_LESS) == D3D_OK);
    EXPECT(all->lpVtbl->Apply(all) == D3D_OK && render(device, D3DRS_ZFUNC) == D3DCMP_GREATER);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_EQUAL) == D3D_OK);
    EXPECT(all->lpVtbl->Capture(all) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_LESS) == D3D_OK);
    EXPECT(all->lpVtbl->Apply(all) == D3D_OK && render(device, D3DRS_ZFUNC) == D3DCMP_EQUAL);
    // A NULL declaration captured is not applied: the device keeps its own.
    {
        static const D3DVERTEXELEMENT9 position[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0}, D3DDECL_END()};
        IDirect3DVertexDeclaration9 *declaration = NULL, *got = NULL;
        EXPECT(device->lpVtbl->CreateVertexDeclaration(device, position, &declaration) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexDeclaration(device, NULL) == D3D_OK);
        EXPECT(all->lpVtbl->Capture(all) == D3D_OK);
        EXPECT(device->lpVtbl->SetVertexDeclaration(device, declaration) == D3D_OK);
        EXPECT(all->lpVtbl->Apply(all) == D3D_OK);
        EXPECT(device->lpVtbl->GetVertexDeclaration(device, &got) == D3D_OK && got == declaration);
        if (got) got->lpVtbl->Release(got);
        EXPECT(device->lpVtbl->SetVertexDeclaration(device, NULL) == D3D_OK);
        declaration->lpVtbl->Release(declaration);
    }

    // Pixel and vertex blocks hold their own lists: ALPHAREF is a pixel state, CULLMODE a vertex state.
    IDirect3DStateBlock9 *pixel = NULL, *vertex = NULL;
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAREF, 0x40) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_CW) == D3D_OK);
    EXPECT(device->lpVtbl->CreateStateBlock(device, D3DSBT_PIXELSTATE, &pixel) == D3D_OK);
    EXPECT(device->lpVtbl->CreateStateBlock(device, D3DSBT_VERTEXSTATE, &vertex) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ALPHAREF, 0x80) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(pixel->lpVtbl->Apply(pixel) == D3D_OK);
    EXPECT(render(device, D3DRS_ALPHAREF) == 0x40 && render(device, D3DRS_CULLMODE) == D3DCULL_NONE);
    EXPECT(vertex->lpVtbl->Apply(vertex) == D3D_OK);
    EXPECT(render(device, D3DRS_CULLMODE) == D3DCULL_CW);
    pixel->lpVtbl->Release(pixel);
    vertex->lpVtbl->Release(vertex);

    // Recording: states set between BeginStateBlock and EndStateBlock go to the block, not the device.
    IDirect3DTexture9 *texture = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, NULL) == D3D_OK);
    // Without a recording, refused, the output left as it was.
    pixel = (IDirect3DStateBlock9 *)0x1;
    EXPECT(device->lpVtbl->EndStateBlock(device, &pixel) == D3DERR_INVALIDCALL && pixel == (IDirect3DStateBlock9 *)0x1);
    pixel = NULL;
    // A recording takes its device reference at EndStateBlock, not at BeginStateBlock.
    ULONG device_refs = refs((IUnknown *)device);
    EXPECT(device->lpVtbl->BeginStateBlock(device) == D3D_OK);
    EXPECT(refs((IUnknown *)device) == device_refs);
    EXPECT(device->lpVtbl->BeginStateBlock(device) == D3DERR_INVALIDCALL);
    EXPECT(all->lpVtbl->Apply(all) == D3DERR_INVALIDCALL);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_CCW) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_TEXTUREFACTOR, 0xff00ff00) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
    EXPECT(device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TFACTOR) == D3D_OK);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)texture) == D3D_OK);
    const float row[4] = {1, 2, 3, 4};
    EXPECT(device->lpVtbl->SetVertexShaderConstantF(device, 7, row, 1) == D3D_OK);
    D3DMATRIX world;
    memset(&world, 0, sizeof world);
    world._11 = world._22 = world._33 = world._44 = 2;
    EXPECT(device->lpVtbl->SetTransform(device, D3DTS_WORLD, &world) == D3D_OK);
    EXPECT(device->lpVtbl->LightEnable(device, 5, TRUE) == D3D_OK);
    IDirect3DStateBlock9 *recorded = NULL;
    EXPECT(device->lpVtbl->EndStateBlock(device, &recorded) == D3D_OK && recorded != NULL);
    // Nothing reached the device.
    EXPECT(render(device, D3DRS_CULLMODE) == D3DCULL_CW && render(device, D3DRS_TEXTUREFACTOR) == 0xffffffff);
    IDirect3DBaseTexture9 *bound = (IDirect3DBaseTexture9 *)1;
    EXPECT(device->lpVtbl->GetTexture(device, 0, &bound) == D3D_OK && bound == NULL);
    float back[4] = {0};
    EXPECT(device->lpVtbl->GetVertexShaderConstantF(device, 7, back, 1) == D3D_OK && back[0] == 0);
    BOOL enabled = 7;
    EXPECT(device->lpVtbl->GetLightEnable(device, 5, &enabled) == D3DERR_INVALIDCALL);
    // The block holds the texture without a reference.
    EXPECT(refs((IUnknown *)texture) == 1);
    EXPECT(texture->lpVtbl->Release(texture) == 0);
    // Applying it sets what was recorded alone (ZFUNC stays).
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZFUNC, D3DCMP_NEVER) == D3D_OK);
    EXPECT(recorded->lpVtbl->Apply(recorded) == D3D_OK);
    EXPECT(render(device, D3DRS_CULLMODE) == D3DCULL_CCW && render(device, D3DRS_TEXTUREFACTOR) == 0xff00ff00 &&
        render(device, D3DRS_ZFUNC) == D3DCMP_NEVER);
    EXPECT(device->lpVtbl->GetTexture(device, 0, &bound) == D3D_OK && bound != NULL);
    bound->lpVtbl->Release(bound);
    EXPECT(device->lpVtbl->GetVertexShaderConstantF(device, 7, back, 1) == D3D_OK && back[0] == 1 && back[3] == 4);
    D3DMATRIX got;
    EXPECT(device->lpVtbl->GetTransform(device, D3DTS_WORLD, &got) == D3D_OK && got._11 == 2);
    EXPECT(device->lpVtbl->GetLightEnable(device, 5, &enabled) == D3D_OK && enabled == 128);

    // A draw sees the applied states: stage 0 selects TEXTUREFACTOR (green).
    struct { float x, y, z, rhw; } quad[4] = {{-0.5f, -0.5f, 0.5f, 1}, {SIZE - 0.5f, -0.5f, 0.5f, 1}, {-0.5f, SIZE - 0.5f, 0.5f, 1},
        {SIZE - 0.5f, SIZE - 0.5f, 0.5f, 1}};
    EXPECT(device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE) == D3D_OK);
    EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE) == D3D_OK);
    EXPECT(device->lpVtbl->BeginScene(device) == D3D_OK);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0, 1, 0) == D3D_OK);
    EXPECT(device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]) == D3D_OK);
    EXPECT(device->lpVtbl->EndScene(device) == D3D_OK);
    uint32_t pixel_value = 0;
    if (pixel_of(device, &pixel_value)) return 1;
    EXPECT(pixel_value == 0x00ff00);
    // The block of all state, applied, puts back TEXTUREFACTOR and stage 0 as they were, and unbinds the texture.
    EXPECT(all->lpVtbl->Apply(all) == D3D_OK);
    EXPECT(render(device, D3DRS_TEXTUREFACTOR) == 0xffffffff);
    EXPECT(device->lpVtbl->GetTexture(device, 0, &bound) == D3D_OK && bound == NULL);

    EXPECT(recorded->lpVtbl->Release(recorded) == 0);
    EXPECT(all->lpVtbl->Release(all) == 0);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    printf("d3d9 state blocks: ok\n");
    return 0;
}
