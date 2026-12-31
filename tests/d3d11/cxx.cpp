// Tezhip's D3D11 header in C++ (tools/com_cxx.py): the interfaces as classes, IIDs by reference
// and __uuidof, on a device that clears a texture and reads it back, queries interfaces both ways,
// and presents nothing else. The same objects serve C and C++ callers.
#include <tezhip/d3d11.h>
#include <cstdio>
#include <cstring>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                               \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

int main() {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    EXPECT(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context) == S_OK);

    // Interfaces by reference and by __uuidof.
    IDXGIDevice *dxgi = nullptr;
    ID3D11Device1 *device1 = nullptr;
    EXPECT(device->QueryInterface(IID_IDXGIDevice, reinterpret_cast<void **>(&dxgi)) == S_OK && dxgi);
    EXPECT(device->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void **>(&device1)) == S_OK &&
           static_cast<void *>(device1) == static_cast<void *>(device));
    EXPECT(&__uuidof(ID3D11Texture2D) == &IID_ID3D11Texture2D);
    IDXGIAdapter *adapter = nullptr;
    EXPECT(dxgi->GetAdapter(&adapter) == S_OK && adapter);
    DXGI_ADAPTER_DESC desc;
    EXPECT(adapter->GetDesc(&desc) == S_OK && desc.Description[0] == 'T');

    // A texture cleared through a view and read back through a staging copy.
    D3D11_TEXTURE2D_DESC td = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *target = nullptr, *staging = nullptr;
    EXPECT(device->CreateTexture2D(&td, nullptr, &target) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(device1->CreateTexture2D(&td, nullptr, &staging) == S_OK);
    ID3D11RenderTargetView *view = nullptr;
    EXPECT(device->CreateRenderTargetView(target, nullptr, &view) == S_OK);
    const FLOAT color[4] = {0, 1, 0, 1};
    context->ClearRenderTargetView(view, color);
    context->CopyResource(staging, target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    uint32_t texel = 0;
    std::memcpy(&texel, mapped.pData, 4);
    context->Unmap(staging, 0);
    EXPECT(texel == 0xff00ff00u);

    // The resource's DXGI face, through the class hierarchy.
    IDXGISurface *surface = nullptr;
    EXPECT(target->QueryInterface(__uuidof(IDXGISurface), reinterpret_cast<void **>(&surface)) == S_OK);
    DXGI_SURFACE_DESC sd;
    EXPECT(surface->GetDesc(&sd) == S_OK && sd.Width == 4);
    ID3D11Resource *resource = target;
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    EXPECT(dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D);

    surface->Release();
    view->Release();
    staging->Release();
    target->Release();
    adapter->Release();
    device1->Release();
    dxgi->Release();
    context->Release();
    EXPECT(device->Release() == 0);
    std::printf("cxx: ok\n");
    return 0;
}
