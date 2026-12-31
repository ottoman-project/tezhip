// Tezhip's sample gate: <d3d10.h> for Direct3D 10 samples. Tezhip's header, with
// D3D10CreateDeviceAndSwapChain the gate's (runtime_d3d10.cpp): it asks for Tezhip's private level standing for 10_0
// (TEZHIP_D3D10_CREATE_DEVICE_PRIVATE), as the external suites do, and notes the
// device, whose work a capture waits for (runtime.cpp's wait_device).
#pragma once
#include <windows.h>
#include "tezhip/d3d10.h"

extern "C" HRESULT tezhip_samples_D3D10CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software,
    UINT flags, UINT sdk, DXGI_SWAP_CHAIN_DESC *desc, IDXGISwapChain **swapchain, ID3D10Device **device);
#define D3D10CreateDeviceAndSwapChain tezhip_samples_D3D10CreateDeviceAndSwapChain
