// Tezhip's sample gate, Direct3D 10 samples (tests/samples/README.md): the gate's
// D3D10CreateDeviceAndSwapChain (d3dx10.cpp has the D3DX10 functions the tutorials call). Test tooling alone.
#include <windows.h>
#include "tezhip/d3d11.h"
#include <d3d10.h>

#undef D3D10CreateDeviceAndSwapChain
extern "C" void tezhip_samples_note_device(ID3D11Device *device);
// Tezhip's private level standing for 10_0, as the external suites ask for it; the
// device made is noted for captures.
extern "C" HRESULT tezhip_samples_D3D10CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software,
    UINT flags, UINT sdk, DXGI_SWAP_CHAIN_DESC *desc, IDXGISwapChain **swapchain, ID3D10Device **device) {
    HRESULT result = D3D10CreateDeviceAndSwapChain(adapter, type, software, flags | TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, sdk, desc,
        swapchain, device);
    if (SUCCEEDED(result) && device && *device) {
        ID3D11Device *d11 = nullptr;
        if (SUCCEEDED((*device)->QueryInterface(IID_ID3D11Device, (void **)&d11))) {
            tezhip_samples_note_device(d11);
            d11->Release();
        }
    }
    return result;
}
