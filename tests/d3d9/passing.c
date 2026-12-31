// What Direct3D 9's methods take and give of each size, which 32-bit programs' calls convert: a program's own
// COM object as private data, called for its count and given back; a float returned; a float among integers; structures
// with pointers and handles, all fields; an array of pointers; an adapter's identifier; the bytes of a refused call's
// output left alone.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

typedef struct mine mine;
struct mine_vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(mine *self, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(mine *self);
    ULONG (STDMETHODCALLTYPE *Release)(mine *self);
};
struct mine { const struct mine_vtbl *vtbl; ULONG count, adds, releases; };
static HRESULT STDMETHODCALLTYPE mine_query(mine *self, REFIID iid, void **out) { (void)self; (void)iid; *out = NULL; return E_NOINTERFACE; }
static ULONG STDMETHODCALLTYPE mine_add_ref(mine *self) { self->adds++; return ++self->count; }
static ULONG STDMETHODCALLTYPE mine_release(mine *self) { self->releases++; return --self->count; }
static const struct mine_vtbl mine_methods = {mine_query, mine_add_ref, mine_release};

int main(void) {
    static const GUID key = {0x7a1c5b02, 0x1d44, 0x4b57, {1, 2, 3, 4, 5, 6, 7, 8}};
    void *layer = layer_metal(16, 16);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK && window);
    IDirect3D9Ex *d3d = NULL;
    EXPECT(Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d) == S_OK);

    // The identifier: its last field written, and nothing past it.
    struct { D3DADAPTER_IDENTIFIER9 v; uint32_t guard; } id;
    memset(&id, 0xa5, sizeof id);
    EXPECT(d3d->lpVtbl->GetAdapterIdentifier(d3d, 0, 0, &id.v) == D3D_OK);
    EXPECT(id.guard == 0xa5a5a5a5 && id.v.WHQLLevel != 0xa5a5a5a5 && id.v.VendorId != 0xa5a5a5a5 && strlen(id.v.Description) < sizeof id.v.Description);

    // The parameters' defaults come back; the fields on each side of the window keep their places.
    struct { D3DPRESENT_PARAMETERS v; uint32_t guard; } p;
    memset(&p, 0, sizeof p);
    p.guard = 0xa5a5a5a5;
    p.v.Windowed = TRUE;
    p.v.SwapEffect = D3DSWAPEFFECT_DISCARD;
    p.v.hDeviceWindow = window;
    p.v.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9Ex *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDeviceEx(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p.v, NULL, &device) == D3D_OK);
    EXPECT(p.v.BackBufferWidth == 16 && p.v.BackBufferHeight == 16 && p.v.BackBufferCount == 1 && p.v.BackBufferFormat != D3DFMT_UNKNOWN);
    EXPECT(p.v.hDeviceWindow == window && p.v.Windowed && p.v.PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE && p.guard == 0xa5a5a5a5);
    IDirect3DSwapChain9 *chain = NULL;
    EXPECT(device->lpVtbl->GetSwapChain(device, 0, &chain) == D3D_OK);
    D3DPRESENT_PARAMETERS back;
    memset(&back, 0xff, sizeof back);
    EXPECT(chain->lpVtbl->GetPresentParameters(chain, &back) == D3D_OK && back.hDeviceWindow == window && back.BackBufferWidth == 16);
    EXPECT(back.PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE && back.SwapEffect == D3DSWAPEFFECT_DISCARD);
    EXPECT(chain->lpVtbl->Release(chain) == 0);
    struct { D3DDEVICE_CREATION_PARAMETERS v; uint32_t guard; } c = {.guard = 0xa5a5a5a5};
    EXPECT(device->lpVtbl->GetCreationParameters(device, &c.v) == D3D_OK && c.v.hFocusWindow == window && c.v.DeviceType == D3DDEVTYPE_HAL);
    EXPECT(c.v.BehaviorFlags == D3DCREATE_HARDWARE_VERTEXPROCESSING && c.guard == 0xa5a5a5a5);

    // Floats: returned (many times, as a register stack left uneven would run out), and between integers.
    for (int k = 0; k < 20; k++) EXPECT(device->lpVtbl->GetNPatchMode(device) == 0.0f);
    EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff336699, 0.25f, 7) == D3D_OK);

    // The program's own object.
    mine own = {&mine_methods, 1, 0, 0}, *found = NULL;
    IDirect3DVertexBuffer9 *vb = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, 64, 0, 0, D3DPOOL_DEFAULT, &vb, NULL) == D3D_OK);
    EXPECT(vb->lpVtbl->SetPrivateData(vb, &key, &own, sizeof(void *), D3DSPD_IUNKNOWN) == D3D_OK && own.count == 2);
    DWORD size = 0;
    EXPECT(vb->lpVtbl->GetPrivateData(vb, &key, NULL, &size) == D3D_OK && size == sizeof(void *));
    struct { mine *v; uint32_t guard; } room = {NULL, 0xa5a5a5a5};
    EXPECT(vb->lpVtbl->GetPrivateData(vb, &key, &room.v, &size) == D3D_OK && (found = room.v) == &own && room.guard == 0xa5a5a5a5 && own.count == 3);
    EXPECT(found->vtbl->Release(found) == 2);
    EXPECT(vb->lpVtbl->FreePrivateData(vb, &key) == D3D_OK && own.count == 1);
    EXPECT(vb->lpVtbl->SetPrivateData(vb, &key, &own, sizeof(void *), D3DSPD_IUNKNOWN) == D3D_OK && own.count == 2);

    // Arrays of pointers, and what a refusal leaves.
    IDirect3DResource9 *many[3] = {(IDirect3DResource9 *)vb, (IDirect3DResource9 *)vb, (IDirect3DResource9 *)vb};
    EXPECT(device->lpVtbl->CheckResourceResidency(device, many, 3) == S_OK);
    void *data = (void *)(uintptr_t)0xdeadbeef;
    EXPECT(vb->lpVtbl->Lock(vb, 60, 64, &data, 0) == D3DERR_INVALIDCALL);
    EXPECT(vb->lpVtbl->Lock(vb, 16, 16, &data, 0) == D3D_OK && data && data != (void *)(uintptr_t)0xdeadbeef);
    memset(data, 1, 16);
    EXPECT(vb->lpVtbl->Unlock(vb) == D3D_OK);
    EXPECT(vb->lpVtbl->Release(vb) == 0 && own.count == 1 && own.adds == own.releases);

    // A locked box: each of its fields, and texels where they say.
    IDirect3DVolumeTexture9 *volume = NULL;
    EXPECT(device->lpVtbl->CreateVolumeTexture(device, 8, 4, 2, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &volume, NULL) == D3D_OK);
    struct { D3DLOCKED_BOX v; uint32_t guard; } box = {.guard = 0xa5a5a5a5};
    EXPECT(volume->lpVtbl->LockBox(volume, 0, &box.v, NULL, 0) == D3D_OK);
    EXPECT(box.v.RowPitch >= 32 && box.v.SlicePitch >= 4 * box.v.RowPitch && box.v.pBits && box.guard == 0xa5a5a5a5);
    memset(box.v.pBits, 0x40, (size_t)box.v.SlicePitch * 2);
    EXPECT(volume->lpVtbl->UnlockBox(volume, 0) == D3D_OK);
    EXPECT(volume->lpVtbl->Release(volume) == 0);

    EXPECT(device->lpVtbl->Release(device) == 0);
    EXPECT(d3d->lpVtbl->Release(d3d) == 0);
    EXPECT(tezhip_d3d9_window_release(window) == S_OK);
    layer_release(layer);
    printf("d3d9 passing: ok\n");
    return 0;
}
