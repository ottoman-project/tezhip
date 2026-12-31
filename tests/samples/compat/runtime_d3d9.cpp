// Tezhip's sample gate, Direct3D 9 samples (tests/samples/README.md): Direct3DCreate9 and
// Direct3DCreate9Ex hand out Tezhip's objects with CreateDevice and CreateDeviceEx replaced in a copy
// of their vtable, noting the device made; a capture waits for its work through an event query
// (tezhip_samples_wait_d3d9, which runtime.cpp's wait_device calls).
#include <windows.h>
#include <cstring>
#include <ctime>
#include "tezhip/d3d9.h"

namespace {
// The vtable slots (IUnknown's three, then IDirect3D9's in order; IDirect3D9Ex's after them).
constexpr int create_device_slot = 16, create_device_ex_slot = 20, d3d9_slots = 17, d3d9ex_slots = 22;
typedef HRESULT (*CreateDeviceFunction)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
typedef HRESULT (*CreateDeviceExFunction)(IDirect3D9Ex *, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS *, D3DDISPLAYMODEEX *,
    IDirect3DDevice9Ex **);
void *plain_slots[d3d9_slots], *ex_slots[d3d9ex_slots];
CreateDeviceFunction original_create;
CreateDeviceExFunction original_create_ex;
IDirect3DDevice9 *last_device;

HRESULT noting_create(IDirect3D9 *self, UINT adapter, D3DDEVTYPE kind, HWND focus, DWORD flags, D3DPRESENT_PARAMETERS *parameters,
    IDirect3DDevice9 **output) {
    HRESULT result = original_create(self, adapter, kind, focus, flags, parameters, output);
    if (SUCCEEDED(result) && output && *output) last_device = *output;
    return result;
}

HRESULT noting_create_ex(IDirect3D9Ex *self, UINT adapter, D3DDEVTYPE kind, HWND focus, DWORD flags, D3DPRESENT_PARAMETERS *parameters,
    D3DDISPLAYMODEEX *mode, IDirect3DDevice9Ex **output) {
    HRESULT result = original_create_ex(self, adapter, kind, focus, flags, parameters, mode, output);
    if (SUCCEEDED(result) && output && *output) last_device = *output;
    return result;
}

// The object's vtable pointer moved to a copy with the noting slots.
void patch(void *object, void **slots, int count, bool ex) {
    void ***vtable = static_cast<void ***>(object);
    std::memcpy(slots, *vtable, sizeof(void *) * count);
    original_create = reinterpret_cast<CreateDeviceFunction>(slots[create_device_slot]);
    slots[create_device_slot] = reinterpret_cast<void *>(noting_create);
    if (ex) {
        original_create_ex = reinterpret_cast<CreateDeviceExFunction>(slots[create_device_ex_slot]);
        slots[create_device_ex_slot] = reinterpret_cast<void *>(noting_create_ex);
    }
    *vtable = slots;
}
}

extern "C" IDirect3D9 *tezhip_samples_Direct3DCreate9(UINT sdk) {
    IDirect3D9 *made = Direct3DCreate9(sdk);
    if (made) patch(made, plain_slots, d3d9_slots, false);
    return made;
}

extern "C" HRESULT tezhip_samples_Direct3DCreate9Ex(UINT sdk, IDirect3D9Ex **output) {
    HRESULT result = Direct3DCreate9Ex(sdk, output);
    if (SUCCEEDED(result) && output && *output) patch(*output, ex_slots, d3d9ex_slots, true);
    return result;
}

// The noted device's work so far, presents included, waited for (at most 10 s).
extern "C" void tezhip_samples_wait_d3d9(void) {
    if (!last_device) return;
    IDirect3DQuery9 *query = nullptr;
    if (last_device->CreateQuery(D3DQUERYTYPE_EVENT, &query) != D3D_OK) return;
    query->Issue(D3DISSUE_END);
    timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (query->GetData(nullptr, 0, D3DGETDATA_FLUSH) == S_FALSE) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (now.tv_sec - start.tv_sec > 10) break;
        timespec pause = { 0, 200000 };
        nanosleep(&pause, nullptr);
    }
    query->Release();
}
