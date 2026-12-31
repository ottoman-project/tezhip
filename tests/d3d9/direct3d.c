// Tezhip's d3d9.dll entry points (libtezhip_d3d9, include/tezhip/d3d9.h): Direct3DCreate9's object answers
// IUnknown and IDirect3D9 but not IDirect3D9Ex, Direct3DCreate9Ex's answers all three as one object, both
// count references, report one adapter and take only D3D_SDK_VERSION (with the debug runtime's bit), and
// the D3DPERF functions report no profiling tool attached.
#include <stdint.h>
#include <stdio.h>
#include "tezhip/d3d9.h"

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

// d3d9.dll's undocumented shader validator (its interface as Wine's tests declare it).
typedef HRESULT (STDMETHODCALLTYPE *validator_callback)(const char *file, int line, uintptr_t unused, uintptr_t id, const char *message, void *context);
typedef struct validator validator;
struct validator_vtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(validator *self, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(validator *self);
    ULONG (STDMETHODCALLTYPE *Release)(validator *self);
    HRESULT (STDMETHODCALLTYPE *Begin)(validator *self, validator_callback callback, void *context, uintptr_t flags);
    HRESULT (STDMETHODCALLTYPE *Instruction)(validator *self, const char *file, int line, const DWORD *tokens, unsigned int count);
    HRESULT (STDMETHODCALLTYPE *End)(validator *self);
};
struct validator { const struct validator_vtbl *vtbl; };
validator *TEZHIP_WINAPI Direct3DShaderValidatorCreate9(void);

static uintptr_t last_id;
static int calls;
static HRESULT STDMETHODCALLTYPE note(const char *file, int line, uintptr_t unused, uintptr_t id, const char *message, void *context) {
    (void)file; (void)line; (void)unused; (void)context;
    if (message) { last_id = id; ++calls; }
    return S_OK;
}

int main(void) {
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    EXPECT(d3d != NULL);
    void *face = NULL;
    EXPECT(d3d->lpVtbl->QueryInterface(d3d, &IID_IDirect3D9Ex, &face) == E_NOINTERFACE && face == NULL);
    EXPECT(d3d->lpVtbl->QueryInterface(d3d, &IID_IUnknown, &face) == S_OK && face == d3d);
    EXPECT(d3d->lpVtbl->Release(d3d) == 1);
    EXPECT(d3d->lpVtbl->AddRef(d3d) == 2);
    EXPECT(d3d->lpVtbl->Release(d3d) == 1);
    EXPECT(d3d->lpVtbl->GetAdapterCount(d3d) == 1);
    EXPECT(d3d->lpVtbl->Release(d3d) == 0);

    EXPECT(Direct3DCreate9(D3D_SDK_VERSION | 0x80000000u) != NULL);
    EXPECT(Direct3DCreate9(0) == NULL);
    EXPECT(Direct3DCreate9(D3D_SDK_VERSION + 1) == NULL);

    IDirect3D9Ex *ex = NULL;
    EXPECT(Direct3DCreate9Ex(D3D_SDK_VERSION, &ex) == S_OK && ex != NULL);
    EXPECT(ex->lpVtbl->QueryInterface(ex, &IID_IDirect3D9, &face) == S_OK && face == ex);
    EXPECT(ex->lpVtbl->QueryInterface(ex, &IID_IDirect3D9Ex, &face) == S_OK && face == ex);
    EXPECT(ex->lpVtbl->Release(ex) == 2);
    EXPECT(ex->lpVtbl->Release(ex) == 1);
    EXPECT(ex->lpVtbl->GetAdapterCount(ex) == 1);
    EXPECT(ex->lpVtbl->Release(ex) == 0);
    EXPECT(Direct3DCreate9Ex(D3D_SDK_VERSION, NULL) == D3DERR_INVALIDCALL);

    EXPECT(D3DPERF_BeginEvent(0, NULL) == -1 && D3DPERF_EndEvent() == -1);
    EXPECT(D3DPERF_GetStatus() == 0 && !D3DPERF_QueryRepeatFrame());
    D3DPERF_SetMarker(0, NULL);
    D3DPERF_SetRegion(0, NULL);
    D3DPERF_SetOptions(0);
    // The shader validator: a version token first; an input register past ps_3_0's reported (0x167), End failing; no
    // version token breaks the session (0xef, 0xf0), and a Begin after it reports 0xeb.
    {
        static const DWORD ps_3_0 = 0xffff0300, end = 0x0000ffff;
        static const DWORD dcl_v9[] = {0x0200001f, 0x80090005, 0x902f0009}, mov_v10[] = {0x02000001, 0x80220002, 0x90ff000a};
        validator *v = Direct3DShaderValidatorCreate9();
        EXPECT(v != NULL);
        EXPECT(v->vtbl->Begin(v, note, NULL, 0) == S_OK);
        EXPECT(v->vtbl->Instruction(v, "f", 1, &ps_3_0, 1) == S_OK);
        EXPECT(v->vtbl->Instruction(v, "f", 2, dcl_v9, 3) == S_OK && calls == 0);
        EXPECT(v->vtbl->Instruction(v, "f", 3, &end, 1) == S_OK);
        EXPECT(v->vtbl->End(v) == S_OK);
        EXPECT(v->vtbl->Begin(v, note, NULL, 0) == S_OK);
        EXPECT(v->vtbl->Instruction(v, "f", 1, &ps_3_0, 1) == S_OK);
        EXPECT(v->vtbl->Instruction(v, "f", 3, mov_v10, 3) == S_OK && calls == 1 && last_id == 0x167);
        EXPECT(v->vtbl->End(v) == E_FAIL);
        EXPECT(v->vtbl->Begin(v, note, NULL, 0) == S_OK);
        EXPECT(v->vtbl->Instruction(v, "f", 1, dcl_v9, 3) == E_FAIL && calls == 3 && last_id == 0xf0);
        EXPECT(v->vtbl->End(v) == E_FAIL);
        EXPECT(v->vtbl->Begin(v, note, NULL, 0) == E_FAIL && last_id == 0xeb);
        EXPECT(v->vtbl->Release(v) == 0);
    }
    printf("d3d9 entry points: ok\n");
    return 0;
}
