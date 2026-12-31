/* Tezhip's external test suites, X3 (tests/suites/README.md, "Policy"): DXGI's tests make the device their
 * DXGI objects belong to through D3D10.1 (D3D10CreateDevice1 at 10_0, then QueryInterface for
 * IDXGIDevice). The suites make Tezhip's Direct3D 10 device at Tezhip's private level
 * for a request of 10_0 or 10_1, as X2 asks for 11_0, through libtezhip_d3d11's tezhip_d3d11_create_d3d10_device
 * (the library libtezhip_d3d10's D3D10CreateDevice1 calls; X3 builds against the compat layer's opaque D3D10
 * interfaces, so it calls that alone). Every other argument is the test's, for Tezhip's rules to answer. */
#include <dlfcn.h>
#include "prelude.h"
#include "d3d11.h"

typedef HRESULT (*create_d3d10_fn)(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE driver_type, HMODULE software, UINT flags, UINT level,
    UINT sdk_version, UINT version1, ID3D10Device1 **device);

HRESULT WINAPI D3D10CreateDevice1(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    D3D10_FEATURE_LEVEL1 level, UINT sdk_version, ID3D10Device1 **device) {
    static create_d3d10_fn create;
    if (!create) create = (create_d3d10_fn)dlsym(RTLD_DEFAULT, "tezhip_d3d11_create_d3d10_device");
    if (device) *device = NULL;
    if (!create) return E_NOTIMPL;
    const UINT tezhip_private = 0x4b454e54; /* TEZHIP_D3D_FEATURE_LEVEL_PRIVATE */
    UINT asked = level == D3D10_FEATURE_LEVEL_10_0 || level == D3D10_FEATURE_LEVEL_10_1 ? tezhip_private : (UINT)level;
    return create(adapter, driver_type, software, flags, asked, sdk_version, 1, device);
}
