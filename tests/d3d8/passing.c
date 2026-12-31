// What Direct3D 8 takes and gives of each size, which 32-bit programs' calls convert (Direct3D 9's:
// tests/d3d9/passing.c): the validators' text, freed by the program; its own COM object as private data; structures
// with a window; an adapter's identifier; and, in a 32-bit program, Direct3D 9's DLL loaded beside this one.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d8.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

HRESULT TEZHIP_WINAPI ValidateVertexShader(const DWORD *tokens, const DWORD *declaration, const D3DCAPS8 *caps, BOOL want, char **errors);
HRESULT TEZHIP_WINAPI ValidatePixelShader(const DWORD *tokens, const D3DCAPS8 *caps, BOOL want, char **errors);
#ifdef _WIN32
void *TEZHIP_WINAPI GetProcessHeap(void);
int TEZHIP_WINAPI HeapFree(void *heap, DWORD flags, void *memory);
void *TEZHIP_WINAPI LoadLibraryA(const char *name);
void *TEZHIP_WINAPI GetProcAddress(void *module, const char *name);
#define FREED(memory) HeapFree(GetProcessHeap(), 0, memory)
#else
#define FREED(memory) (free(memory), 1)
#endif

typedef struct mine mine;
struct mine_vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(mine *self, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(mine *self);
    ULONG (STDMETHODCALLTYPE *Release)(mine *self);
};
struct mine { const struct mine_vtbl *vtbl; ULONG count; };
static HRESULT STDMETHODCALLTYPE mine_query(mine *self, REFIID iid, void **out) { (void)self; (void)iid; *out = NULL; return E_NOINTERFACE; }
static ULONG STDMETHODCALLTYPE mine_add_ref(mine *self) { return ++self->count; }
static ULONG STDMETHODCALLTYPE mine_release(mine *self) { return --self->count; }
static const struct mine_vtbl mine_methods = {mine_query, mine_add_ref, mine_release};

int main(void) {
    static const DWORD good[] = {0xfffe0101, 0x00000001, 0xc00f0000, 0x90e40000, 0x0000ffff}, bad[] = {0xfffe0200, 0x0000ffff}, pixel[] = {0xffff0101, 0x0000ffff};
    char *const untouched = (char *)(uintptr_t)0xdeadbeef, *text = untouched;
    EXPECT(ValidateVertexShader(good, NULL, NULL, TRUE, &text) == S_OK && text && text != untouched && !text[0] && FREED(text));
    EXPECT(ValidateVertexShader(bad, NULL, NULL, TRUE, &text) == E_FAIL && text && strlen(text) > 10 && FREED(text));
    EXPECT(ValidateVertexShader(bad, NULL, NULL, FALSE, &text) == E_FAIL && text && !text[0] && FREED(text));
    EXPECT(ValidateVertexShader(good, NULL, NULL, FALSE, NULL) == S_OK);
    EXPECT(ValidatePixelShader(pixel, NULL, TRUE, &text) == S_OK && text && !text[0] && FREED(text));
    text = untouched;
    EXPECT(ValidatePixelShader(NULL, NULL, TRUE, &text) == E_FAIL && text == untouched);

    static const GUID key = {0x7a1c5b02, 0x1d44, 0x4b57, {1, 2, 3, 4, 5, 6, 7, 8}};
    void *layer = layer_metal(16, 16);
    HWND window = NULL;
    EXPECT(tezhip_d3d8_window_from_layer(layer, &window) == S_OK && window);
    IDirect3D8 *d3d = Direct3DCreate8(D3D_SDK_VERSION);
    EXPECT(d3d);
    struct { D3DADAPTER_IDENTIFIER8 v; uint32_t guard; } id;
    memset(&id, 0xa5, sizeof id);
    EXPECT(d3d->lpVtbl->GetAdapterIdentifier(d3d, 0, 0, &id.v) == D3D_OK);
    EXPECT(id.guard == 0xa5a5a5a5 && id.v.WHQLLevel != 0xa5a5a5a5 && id.v.VendorId != 0xa5a5a5a5 && strlen(id.v.Description) < sizeof id.v.Description);
    struct { D3DPRESENT_PARAMETERS v; uint32_t guard; } p;
    memset(&p, 0, sizeof p);
    p.guard = 0xa5a5a5a5;
    p.v.Windowed = TRUE;
    p.v.SwapEffect = D3DSWAPEFFECT_DISCARD;
    p.v.hDeviceWindow = window;
    p.v.BackBufferFormat = D3DFMT_X8R8G8B8;
    IDirect3DDevice8 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p.v, &device) == D3D_OK);
    // (Direct3D 8 writes the count back alone.)
    EXPECT(p.v.BackBufferWidth == 0 && p.v.BackBufferHeight == 0 && p.v.BackBufferCount == 1 && p.v.hDeviceWindow == window && p.guard == 0xa5a5a5a5);
    struct { D3DDEVICE_CREATION_PARAMETERS v; uint32_t guard; } c = {.guard = 0xa5a5a5a5};
    EXPECT(device->lpVtbl->GetCreationParameters(device, &c.v) == D3D_OK && c.v.hFocusWindow == window && c.guard == 0xa5a5a5a5);
    EXPECT(c.v.BehaviorFlags == D3DCREATE_HARDWARE_VERTEXPROCESSING);

    mine own = {&mine_methods, 1}, *found = NULL;
    IDirect3DTexture8 *texture = NULL;
    EXPECT(device->lpVtbl->CreateTexture(device, 8, 8, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture) == D3D_OK);
    EXPECT(texture->lpVtbl->SetPrivateData(texture, &key, &own, sizeof(void *), D3DSPD_IUNKNOWN) == D3D_OK && own.count == 2);
    DWORD size = sizeof found;
    EXPECT(texture->lpVtbl->GetPrivateData(texture, &key, &found, &size) == D3D_OK && found == &own && own.count == 3);
    EXPECT(found->vtbl->Release(found) == 2);
    EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture8 *)texture) == D3D_OK);
    IDirect3DBaseTexture8 *bound = NULL;
    EXPECT(device->lpVtbl->GetTexture(device, 0, &bound) == D3D_OK && bound == (IDirect3DBaseTexture8 *)texture && bound->lpVtbl->GetType(bound) == D3DRTYPE_TEXTURE);
    bound->lpVtbl->Release(bound);
#ifdef __i386__
    // Direct3D 9 beside it: the same 64-bit half, asked by a second DLL.
    IUnknown *(TEZHIP_WINAPI *create9)(UINT) = GetProcAddress(LoadLibraryA("d3d9.dll"), "Direct3DCreate9");
    IUnknown *nine = create9 ? create9(32) : NULL;
    EXPECT(nine && nine->lpVtbl->AddRef(nine) == 2 && nine->lpVtbl->Release(nine) == 1);
    EXPECT(((UINT (STDMETHODCALLTYPE **)(IUnknown *))nine->lpVtbl)[4](nine) == 1);     // GetAdapterCount
    EXPECT(nine->lpVtbl->Release(nine) == 0);
#endif
    EXPECT(device->lpVtbl->SetTexture(device, 0, NULL) == D3D_OK);
    EXPECT(texture->lpVtbl->Release(texture) == 0 && own.count == 1);
    EXPECT(device->lpVtbl->Release(device) == 0);
    EXPECT(d3d->lpVtbl->Release(d3d) == 0);
    EXPECT(tezhip_d3d8_window_release(window) == S_OK);
    layer_release(layer);
    printf("d3d8 passing: ok\n");
    return 0;
}
