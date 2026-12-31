/* Tezhip's external test suites, X12 to X14 (tests/suites/README.md, "Policy"): Wine's Direct3D 10 tests make
 * their devices with D3D10CreateDevice and D3D10CreateDeviceAndSwapChain (10_0 implied) and D3D10CreateDevice1
 * and D3D10CreateDeviceAndSwapChain1 (a level each). The suites ask for them at Tezhip's private level, as X2 asks for 11_0: with TEZHIP_D3D10_CREATE_DEVICE_PRIVATE
 * added to the flags, which makes a device at the private level keeping the rules of the level asked (10_0 for
 * D3D10CreateDevice and D3D10CreateDeviceAndSwapChain, the 1 forms' 10_0 or 10_1). Every other argument is the
 * test's, so Tezhip's own rules (driver types, SDK versions, flags, 9_x levels) answer it. The level asked for
 * is remembered, and the device's GetFeatureLevel, ID3D10Device1's and its D3D11 device's, reports it for the
 * private level (tezhip_suites_feature_level10 and tezhip_suites_d3d10_level, through the generated macros).
 *
 * Effects: Tezhip compiles no HLSL (D3D10CompileEffectFromMemory answers E_NOTIMPL), so the suites compile
 * them with vkd3d's compiler and the fx_4_0 profile, at d3dcompiler version 39 as Wine's d3d10.dll does;
 * Tezhip's effect framework then reads the result. */
#include "prelude.h"
#include "d3d11.h"
#include "d3dcompiler.h"
#undef D3D10CreateDevice
#undef D3D10CreateDevice1
#undef D3D10CreateDeviceAndSwapChain
#undef D3D10CreateDeviceAndSwapChain1
#undef D3D10CompileEffectFromMemory

/* The devices the suites made, each with its D3D11 device and the level it asked for (the newest replaces the
 * oldest). */
static struct { void *device; void *device11; D3D10_FEATURE_LEVEL1 level; } made[64];
static unsigned int made_next;
static void remember(void *device, D3D10_FEATURE_LEVEL1 level) {
    ID3D10Device *d3d10 = device;
    ID3D11Device *d3d11 = NULL;
    if (SUCCEEDED(d3d10->lpVtbl->QueryInterface(d3d10, &IID_ID3D11Device, (void **)&d3d11))) d3d11->lpVtbl->Release(d3d11);
    for (unsigned int i = 0; i < sizeof(made) / sizeof(made[0]); ++i) {
        if (made[i].device == device) { made[i].device11 = d3d11; made[i].level = level; return; }
    }
    made[made_next].device = device;
    made[made_next].device11 = d3d11;
    made[made_next].level = level;
    made_next = (made_next + 1) % (sizeof(made) / sizeof(made[0]));
}
D3D_FEATURE_LEVEL tezhip_suites_d3d10_level(void *device) {
    for (unsigned int i = 0; i < sizeof(made) / sizeof(made[0]); ++i) {
        if (made[i].device11 && made[i].device11 == device) return (D3D_FEATURE_LEVEL)made[i].level;
    }
    return 0;
}
D3D10_FEATURE_LEVEL1 tezhip_suites_feature_level10(void *device, D3D10_FEATURE_LEVEL1 level) {
    if (level != TEZHIP_D3D10_FEATURE_LEVEL_PRIVATE) return level;
    for (unsigned int i = 0; i < sizeof(made) / sizeof(made[0]); ++i) {
        if (made[i].device == device) return made[i].level;
    }
    return D3D10_FEATURE_LEVEL_10_0;
}
/* The flags for a level: the private flag added for 10_0 and 10_1. */
static UINT private_flags(UINT flags, D3D10_FEATURE_LEVEL1 level) {
    return level == D3D10_FEATURE_LEVEL_10_0 || level == D3D10_FEATURE_LEVEL_10_1 ? flags | TEZHIP_D3D10_CREATE_DEVICE_PRIVATE : flags;
}

HRESULT tezhip_suites_D3D10CreateDevice(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    UINT sdk_version, ID3D10Device **device) {
    HRESULT result = D3D10CreateDevice(adapter, driver_type, software, flags | TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, sdk_version, device);
    if (SUCCEEDED(result) && device && *device) remember(*device, D3D10_FEATURE_LEVEL_10_0);
    return result;
}
HRESULT tezhip_suites_D3D10CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE driver_type, HMODULE software,
    UINT flags, UINT sdk_version, DXGI_SWAP_CHAIN_DESC *swapchain_desc, IDXGISwapChain **swapchain, ID3D10Device **device) {
    HRESULT result = D3D10CreateDeviceAndSwapChain(adapter, driver_type, software, flags | TEZHIP_D3D10_CREATE_DEVICE_PRIVATE,
        sdk_version, swapchain_desc, swapchain, device);
    if (SUCCEEDED(result) && device && *device) remember(*device, D3D10_FEATURE_LEVEL_10_0);
    return result;
}
HRESULT tezhip_suites_D3D10CreateDevice1(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    D3D10_FEATURE_LEVEL1 level, UINT sdk_version, ID3D10Device1 **device) {
    HRESULT result = D3D10CreateDevice1(adapter, driver_type, software, private_flags(flags, level), level, sdk_version, device);
    if (SUCCEEDED(result) && device && *device) remember(*device, level);
    return result;
}
HRESULT tezhip_suites_D3D10CreateDeviceAndSwapChain1(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE driver_type, HMODULE software,
    UINT flags, D3D10_FEATURE_LEVEL1 level, UINT sdk_version, DXGI_SWAP_CHAIN_DESC *swapchain_desc, IDXGISwapChain **swapchain,
    ID3D10Device1 **device) {
    HRESULT result = D3D10CreateDeviceAndSwapChain1(adapter, driver_type, software, private_flags(flags, level), level, sdk_version,
        swapchain_desc, swapchain, device);
    if (SUCCEEDED(result) && device && *device) remember(*device, level);
    return result;
}

/* As Wine's d3d10.dll compiles them: d3dcompiler version 39's behaviour, which writes empty constant buffers ($Globals)
 * into effects as Microsoft's compiler does. */
HRESULT D3DCompile2VKD3D(const void *data, SIZE_T data_size, const char *filename, const D3D_SHADER_MACRO *defines, ID3DInclude *include,
    const char *entrypoint, const char *target, UINT flags, UINT effect_flags, UINT secondary_flags, const void *secondary_data,
    SIZE_T secondary_data_size, ID3DBlob **shader, ID3DBlob **error_messages, unsigned int compiler_version);
HRESULT tezhip_suites_D3D10CompileEffectFromMemory(void *data, SIZE_T size, const char *filename, const D3D10_SHADER_MACRO *defines,
    ID3D10Include *include, UINT hlsl_flags, UINT fx_flags, ID3D10Blob **effect, ID3D10Blob **errors) {
    return D3DCompile2VKD3D(data, size, filename, defines, include, NULL, "fx_4_0", hlsl_flags, fx_flags, 0, NULL, 0, effect, errors, 39);
}
