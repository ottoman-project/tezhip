/* Tezhip's external test suites (tests/suites/README.md): <d3d11_4.h> for third-party D3D11 tests, over
 * Tezhip's own header: its declarations, each method's COBJMACROS macro (generated from it by
 * tests/suites/tools/cobjmacros.py), the SDK's data declarations it leaves out (tezhip_suites_sdk.h,
 * generated from Wine's IDL files by tests/suites/tools/idl_data.py), and the few others the tests need
 * (tezhip_suites_d3d.h). No interface Tezhip's header lacks is declared. */
#ifndef TEZHIP_SUITES_D3D11_4_H
#define TEZHIP_SUITES_D3D11_4_H
#include "windows.h"
#include "tezhip/d3d11.h"
#include "tezhip_suites_cobjmacros.h"
#ifdef TEZHIP_SUITES_D3D12
#include "tezhip_suites_sdk12.h"
#elif defined(TEZHIP_SUITES_D3D10)
/* X12 to X14: Tezhip's Direct3D 10 header and its macros, and the SDK's data less what it declares. */
#include "tezhip/d3d10.h"
#include "tezhip_suites_cobjmacros_d3d10.h"
#include "tezhip_suites_sdk10.h"
#else
#include "tezhip_suites_sdk.h"
#endif
#include "tezhip_suites_d3d.h"
/* The tests' own D3D11CreateDevice and D3D11CreateDeviceAndSwapChain calls are the suites' (Tezhip's,
 * at its private level: tests/suites/README.md, "Policy"). */
#define D3D11CreateDevice tezhip_suites_D3D11CreateDevice
#define D3D11CreateDeviceAndSwapChain tezhip_suites_D3D11CreateDeviceAndSwapChain
/* DXGI's factories, Tezhip's where it exports them (tests/suites/compat/win32.c). */
HRESULT tezhip_suites_CreateDXGIFactory(REFIID riid, void **factory);
HRESULT tezhip_suites_CreateDXGIFactory1(REFIID riid, void **factory);
HRESULT tezhip_suites_CreateDXGIFactory2(UINT flags, REFIID riid, void **factory);
#define CreateDXGIFactory tezhip_suites_CreateDXGIFactory
#define CreateDXGIFactory1 tezhip_suites_CreateDXGIFactory1
#define CreateDXGIFactory2 tezhip_suites_CreateDXGIFactory2
#ifdef TEZHIP_SUITES_D3D10
/* X12 to X14: the tests' device creation is the suites' (wine/d3d10_device.c), at Tezhip's private level for
 * 10_0 and 10_1, and their effects are compiled with vkd3d's D3DCompile, as Tezhip compiles no HLSL. */
HRESULT tezhip_suites_D3D10CreateDevice(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    UINT sdk_version, ID3D10Device **device);
HRESULT tezhip_suites_D3D10CreateDevice1(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    D3D10_FEATURE_LEVEL1 level, UINT sdk_version, ID3D10Device1 **device);
HRESULT tezhip_suites_D3D10CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE driver_type, HMODULE software,
    UINT flags, UINT sdk_version, DXGI_SWAP_CHAIN_DESC *swapchain_desc, IDXGISwapChain **swapchain, ID3D10Device **device);
HRESULT tezhip_suites_D3D10CreateDeviceAndSwapChain1(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE driver_type, HMODULE software,
    UINT flags, D3D10_FEATURE_LEVEL1 level, UINT sdk_version, DXGI_SWAP_CHAIN_DESC *swapchain_desc, IDXGISwapChain **swapchain,
    ID3D10Device1 **device);
HRESULT tezhip_suites_D3D10CompileEffectFromMemory(void *data, SIZE_T size, const char *filename, const D3D10_SHADER_MACRO *defines,
    ID3D10Include *include, UINT hlsl_flags, UINT fx_flags, ID3D10Blob **effect, ID3D10Blob **errors);
D3D10_FEATURE_LEVEL1 tezhip_suites_feature_level10(void *device, D3D10_FEATURE_LEVEL1 level);
#define D3D10CreateDevice tezhip_suites_D3D10CreateDevice
#define D3D10CreateDevice1 tezhip_suites_D3D10CreateDevice1
#define D3D10CreateDeviceAndSwapChain tezhip_suites_D3D10CreateDeviceAndSwapChain
#define D3D10CreateDeviceAndSwapChain1 tezhip_suites_D3D10CreateDeviceAndSwapChain1
#define D3D10CompileEffectFromMemory tezhip_suites_D3D10CompileEffectFromMemory
#endif
#endif
