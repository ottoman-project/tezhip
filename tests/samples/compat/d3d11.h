/* Tezhip's D3D11 sample gate: <d3d11.h> and its relatives (d3d11_1.h to d3d11_4.h, dxgi.h to
 * dxgi1_6.h) are Tezhip's header, whose C++ interfaces the samples call. Device creation asks for
 * Tezhip's private feature level wherever the sample's list holds 11_0, as the external suites do
 * (tests/suites/README.md, "Policy"), through the runtime (tests/samples/compat/runtime.cpp). */
#ifndef TEZHIP_SAMPLES_D3D11_H
#define TEZHIP_SAMPLES_D3D11_H
#include <windows.h>
#include <tezhip/d3d11.h>
/* The SDK's data declarations beyond Tezhip's header and these (tests/samples/samples.py generates
 * them from Wine's IDL files): constants, enumerators, IIDs, and C declarations of interfaces Tezhip
 * does not implement. */
#define TEZHIP_SUITES_IID(name, d1, d2, d3, b0, b1, b2, b3, b4, b5, b6, b7) \
    static const IID IID_##name __attribute__((unused)) = { d1, d2, d3, { b0, b1, b2, b3, b4, b5, b6, b7 } };
#include <tezhip_samples_sdk.h>
extern "C" HRESULT tezhip_samples_D3D11CreateDevice(IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk_version, ID3D11Device **device, D3D_FEATURE_LEVEL *level,
    ID3D11DeviceContext **context);
extern "C" HRESULT tezhip_samples_D3D11CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, HMODULE software,
    UINT flags, const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk_version, const DXGI_SWAP_CHAIN_DESC *swapchain_desc,
    IDXGISwapChain **swapchain, ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context);
#define D3D11CreateDevice tezhip_samples_D3D11CreateDevice
#define D3D11CreateDeviceAndSwapChain tezhip_samples_D3D11CreateDeviceAndSwapChain
inline UINT D3D11CalcSubresource(UINT mip, UINT layer, UINT mips) { return mip + layer * mips; }
#endif
