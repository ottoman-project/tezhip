/* A D3D11 device's DXGI objects: its IDXGIDevice (the same object as the device), the adapter it
 * was made on, devices made on that adapter, factories, windows over CAMetalLayers and swap chains
 * on them; DXGI 1.0 to 1.6's adapter and factory interfaces (newer_interfaces). */
#include <tezhip/d3d11.h>
#include <stdio.h>
#include <string.h>

static const GUID d3d10_device = {0x9b7e4c0f, 0x342c, 0x4106, {0xa1, 0x9f, 0x4f, 0x27, 0x04, 0xf6, 0x89, 0xf0}};
static const GUID d3d10_device1 = {0x9b7e4c8f, 0x342c, 0x4106, {0xa1, 0x9f, 0x4f, 0x27, 0x04, 0xf6, 0x89, 0xf0}};
#define TRUE 1
/* The GPU's own vendor: Apple's but on Linux. */
#if defined(__linux__) || defined(HOST_LINUX)
#define GPU_VENDOR(id) ((id) == 0x10de || (id) == 0x1002 || (id) == 0x8086)
#else
#define GPU_VENDOR(id) ((id) == 0x106b)
#endif
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

/* Windowless layers (tests/vulkan/layer.m). */
void *layer_metal(double width, double height);
void layer_resize(void *layer, double width, double height);
void *layer_plain(void);
void layer_release(void *layer);

static ULONG refs(IUnknown *object) {
    object->lpVtbl->AddRef(object);
    return object->lpVtbl->Release(object);
}

/* DXGI 1.0 to 1.6's adapter and factory interfaces: a CreateDXGIFactory factory without
 * IDXGIFactory1; IDXGIFactory6's adapters by preference, IDXGIFactory7's adapter-change events;
 * IDXGIAdapter3's video memory (all local on Apple GPUs) and reservations, IDXGIAdapter4's GetDesc3,
 * and CheckInterfaceSupport answering IDXGIDevice. */
static int newer_interfaces(void) {
    IUnknown *legacy = NULL, *face = (IUnknown *)0x1;
    EXPECT(CreateDXGIFactory(&IID_IDXGIFactory, (void **)&legacy) == S_OK);
    EXPECT(legacy->lpVtbl->QueryInterface(legacy, &IID_IDXGIFactory1, (void **)&face) == E_NOINTERFACE && !face);
    EXPECT(legacy->lpVtbl->QueryInterface(legacy, &IID_IDXGIFactory7, (void **)&face) == S_OK);
    face->lpVtbl->Release(face);
    legacy->lpVtbl->Release(legacy);
    face = (IUnknown *)0x1;
    EXPECT(CreateDXGIFactory(&IID_IDXGIFactory1, (void **)&face) == E_NOINTERFACE && !face);

    IDXGIFactory7 *factory = NULL;
    EXPECT(CreateDXGIFactory2(0, &IID_IDXGIFactory7, (void **)&factory) == S_OK);
    EXPECT(factory->lpVtbl->GetCreationFlags(factory) == 0);
    IDXGIAdapter4 *adapter = NULL, *none = (IDXGIAdapter4 *)0x1;
    EXPECT(factory->lpVtbl->EnumAdapterByGpuPreference(factory, 0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, &IID_IDXGIAdapter4,
                                                         (void **)&adapter) == S_OK);
    EXPECT(factory->lpVtbl->EnumAdapterByGpuPreference(factory, 1, DXGI_GPU_PREFERENCE_UNSPECIFIED, &IID_IDXGIAdapter4,
                                                         (void **)&none) == DXGI_ERROR_NOT_FOUND && !none);
    EXPECT(factory->lpVtbl->EnumAdapterByGpuPreference(factory, 0, (DXGI_GPU_PREFERENCE)3, &IID_IDXGIAdapter4, (void **)&none) ==
           E_INVALIDARG);
    DWORD cookie = 0;
    EXPECT(factory->lpVtbl->RegisterAdaptersChangedEvent(factory, (HANDLE)0x10, &cookie) == S_OK && cookie);
    EXPECT(factory->lpVtbl->UnregisterAdaptersChangedEvent(factory, cookie) == S_OK);

    DXGI_ADAPTER_DESC2 d2;
    DXGI_ADAPTER_DESC3 d3;
    EXPECT(adapter->lpVtbl->GetDesc2(adapter, &d2) == S_OK && adapter->lpVtbl->GetDesc3(adapter, &d3) == S_OK);
    EXPECT(!memcmp(d3.Description, d2.Description, sizeof d2.Description) && d3.DedicatedVideoMemory == d2.DedicatedVideoMemory &&
           d3.AdapterLuid.LowPart == d2.AdapterLuid.LowPart && d3.Flags == DXGI_ADAPTER_FLAG3_NONE);
    DXGI_QUERY_VIDEO_MEMORY_INFO local, remote;
    EXPECT(adapter->lpVtbl->QueryVideoMemoryInfo(adapter, 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local) == S_OK);
    /* (A 32-bit program's DedicatedVideoMemory stops at 3 GiB.) */
    EXPECT(local.Budget && local.AvailableForReservation <= local.Budget && !local.CurrentReservation);
    if (sizeof(SIZE_T) != 4 || d2.DedicatedVideoMemory != 0xc0000000u)
        EXPECT(local.Budget <= d2.DedicatedVideoMemory);
    if (d2.VendorId == 0x106b)
        EXPECT(sizeof(SIZE_T) == 4 && d2.DedicatedVideoMemory == 0xc0000000u ? local.Budget >= 0xc0000000u : local.Budget == d2.DedicatedVideoMemory);
    UINT64 fixed_budget = local.Budget;
    EXPECT(adapter->lpVtbl->QueryVideoMemoryInfo(adapter, 0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &remote) == S_OK && !remote.Budget);
    EXPECT(adapter->lpVtbl->QueryVideoMemoryInfo(adapter, 0, (DXGI_MEMORY_SEGMENT_GROUP)2, &remote) == E_INVALIDARG);
    EXPECT(adapter->lpVtbl->QueryVideoMemoryInfo(adapter, 1, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &remote) == E_INVALIDARG);
    EXPECT(adapter->lpVtbl->SetVideoMemoryReservation(adapter, 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, 4096) == S_OK);
    EXPECT(adapter->lpVtbl->QueryVideoMemoryInfo(adapter, 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local) == S_OK &&
           local.CurrentReservation == 4096 && local.Budget == fixed_budget);
    EXPECT(adapter->lpVtbl->SetVideoMemoryReservation(adapter, 0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, 1) == E_INVALIDARG);
    EXPECT(adapter->lpVtbl->RegisterVideoMemoryBudgetChangeNotificationEvent(adapter, NULL, &cookie) == DXGI_ERROR_INVALID_CALL);
    LARGE_INTEGER version = {.QuadPart = 0};
    EXPECT(adapter->lpVtbl->CheckInterfaceSupport(adapter, &IID_IDXGIDevice, &version) == S_OK && version.QuadPart);
    version.QuadPart = 7;
    EXPECT(adapter->lpVtbl->CheckInterfaceSupport(adapter, &IID_ID3D11Device, &version) == DXGI_ERROR_UNSUPPORTED &&
           version.QuadPart == 7);
    EXPECT(adapter->lpVtbl->Release(adapter) == 0);
    EXPECT(factory->lpVtbl->Release(factory) == 0);
    return 0;
}

/* Devices made and released one by one keep opening: NVIDIA's Linux driver, unloaded and loaded again each time, stopped after 18. */
static int devices_in_turn(void) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    for (int k = 0; k < 30; ++k) {
        ID3D11Device *d = NULL;
        EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, NULL) == S_OK);
        EXPECT(d->lpVtbl->Release(d) == 0);
    }
    return 0;
}

int main(void) {
    EXPECT(!newer_interfaces());
    EXPECT(!devices_in_turn());
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    /* The debug layer, BGRA support and the runtime's tuning flags are taken. */
    const UINT flags = D3D11_CREATE_DEVICE_DEBUG | D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_SINGLETHREADED;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags, &level, 1, D3D11_SDK_VERSION, &d, NULL, NULL) == S_OK);
    EXPECT(d->lpVtbl->GetCreationFlags(d) == flags);

    /* IDXGIDevice and its later forms are the device; IUnknown is the device's pointer. */
    IDXGIDevice *dxgi = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_IDXGIDevice, (void **)&dxgi) == S_OK && dxgi);
    EXPECT(refs((IUnknown *)d) == 2);
    IUnknown *unknown = NULL;
    EXPECT(dxgi->lpVtbl->QueryInterface(dxgi, &IID_IUnknown, (void **)&unknown) == S_OK && unknown == (IUnknown *)d);
    unknown->lpVtbl->Release(unknown);
    ID3D11Device *back = NULL;
    EXPECT(dxgi->lpVtbl->QueryInterface(dxgi, &IID_ID3D11Device, (void **)&back) == S_OK && back == d);
    back->lpVtbl->Release(back);
    IDXGIDevice3 *dxgi3 = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_IDXGIDevice3, (void **)&dxgi3) == S_OK && (void *)dxgi3 == (void *)dxgi);
    IDXGIObject *object = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_IDXGIObject, (void **)&object) == S_OK && (void *)object == (void *)dxgi);
    object->lpVtbl->Release(object);

    /* The device's adapter, named for Tezhip and its target. */
    IDXGIAdapter *adapter = NULL;
    EXPECT(dxgi->lpVtbl->GetAdapter(dxgi, &adapter) == S_OK && adapter);
    EXPECT(refs((IUnknown *)adapter) == 2);
    DXGI_ADAPTER_DESC desc;
    EXPECT(adapter->lpVtbl->GetDesc(adapter, NULL) == E_INVALIDARG);
    EXPECT(adapter->lpVtbl->GetDesc(adapter, &desc) == S_OK);
    char name[129] = {0};
    for (int i = 0; i < 128 && desc.Description[i]; i++)
        name[i] = (char)desc.Description[i];
    EXPECT(strncmp(name, "Tezhip Metal (", 13) == 0 || strncmp(name, "Tezhip Vulkan (", 14) == 0);
    EXPECT(name[strlen(name) - 1] == ')');
    EXPECT(GPU_VENDOR(desc.VendorId) && desc.DedicatedVideoMemory > 0 && desc.AdapterLuid.LowPart != 0);
    IDXGIAdapter2 *adapter2 = NULL;
    EXPECT(adapter->lpVtbl->QueryInterface(adapter, &IID_IDXGIAdapter2, (void **)&adapter2) == S_OK && (void *)adapter2 == (void *)adapter);
    DXGI_ADAPTER_DESC2 desc2;
    EXPECT(adapter2->lpVtbl->GetDesc2(adapter2, &desc2) == S_OK);
    EXPECT(!memcmp(desc2.Description, desc.Description, sizeof(desc.Description)) && desc2.Flags == DXGI_ADAPTER_FLAG_NONE);
    EXPECT(desc2.AdapterLuid.LowPart == desc.AdapterLuid.LowPart && desc2.AdapterLuid.HighPart == desc.AdapterLuid.HighPart);
    adapter2->lpVtbl->Release(adapter2);
    IDXGIOutput *output = (IDXGIOutput *)1;
#ifdef _WIN32   // Windows has monitors of its own.
    EXPECT(adapter->lpVtbl->EnumOutputs(adapter, 0, &output) == S_OK && output);
    output->lpVtbl->Release(output);
#else
    EXPECT(adapter->lpVtbl->EnumOutputs(adapter, 0, &output) == DXGI_ERROR_NOT_FOUND && output == NULL);
#endif
    LARGE_INTEGER version;
    EXPECT(adapter->lpVtbl->CheckInterfaceSupport(adapter, &IID_ID3D11Device, &version) == DXGI_ERROR_UNSUPPORTED);
    /* Direct3D 10's interfaces where a real 10_0 is made, which Direct3D 11 programs look for in an adapter too. */
    const D3D_FEATURE_LEVEL ten = D3D_FEATURE_LEVEL_10_0;
    ID3D11Device *real = NULL;
    const HRESULT made = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &ten, 1, D3D11_SDK_VERSION, &real, NULL, NULL);
    if (real) real->lpVtbl->Release(real);
    const HRESULT supported = made == S_OK ? S_OK : DXGI_ERROR_UNSUPPORTED;
    version.QuadPart = 0;
    EXPECT(adapter->lpVtbl->CheckInterfaceSupport(adapter, &d3d10_device, &version) == supported && !version.QuadPart == !!supported);
    EXPECT(adapter->lpVtbl->CheckInterfaceSupport(adapter, &d3d10_device1, NULL) == supported);

    /* The device's parent is its adapter. */
    IDXGIAdapter1 *parent = NULL;
    EXPECT(dxgi->lpVtbl->GetParent(dxgi, &IID_IDXGIAdapter1, (void **)&parent) == S_OK && (void *)parent == (void *)adapter);
    parent->lpVtbl->Release(parent);

    /* IDXGIDevice's settings. */
    INT priority = 99;
    EXPECT(dxgi->lpVtbl->GetGPUThreadPriority(dxgi, &priority) == S_OK && priority == 0);
    EXPECT(dxgi->lpVtbl->SetGPUThreadPriority(dxgi, 8) == E_INVALIDARG);
    EXPECT(dxgi->lpVtbl->SetGPUThreadPriority(dxgi, -7) == S_OK);
    EXPECT(dxgi->lpVtbl->GetGPUThreadPriority(dxgi, &priority) == S_OK && priority == -7);
    UINT latency = 0;
    EXPECT(dxgi3->lpVtbl->GetMaximumFrameLatency(dxgi3, &latency) == S_OK && latency == 3);
    EXPECT(dxgi3->lpVtbl->SetMaximumFrameLatency(dxgi3, 17) == DXGI_ERROR_INVALID_CALL);
    EXPECT(dxgi3->lpVtbl->SetMaximumFrameLatency(dxgi3, 1) == S_OK);
    EXPECT(dxgi3->lpVtbl->GetMaximumFrameLatency(dxgi3, &latency) == S_OK && latency == 1);
    EXPECT(dxgi3->lpVtbl->SetMaximumFrameLatency(dxgi3, 0) == S_OK);
    EXPECT(dxgi3->lpVtbl->GetMaximumFrameLatency(dxgi3, &latency) == S_OK && latency == 3);
    dxgi3->lpVtbl->Release(dxgi3);
    D3D11_BUFFER_DESC info = {.ByteWidth = 64, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_VERTEX_BUFFER};
    ID3D11Buffer *buffer = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &info, NULL, &buffer) == S_OK);
    IUnknown *resident[1] = {(IUnknown *)buffer};
    DXGI_RESIDENCY residency = 0;
    EXPECT(dxgi->lpVtbl->QueryResourceResidency(dxgi, resident, &residency, 1) == S_OK && residency == DXGI_RESIDENCY_FULLY_RESIDENT);
    buffer->lpVtbl->Release(buffer);
    dxgi->lpVtbl->Release(dxgi);
    EXPECT(refs((IUnknown *)d) == 1);

    /* A device made on the adapter shares it; the adapter must come with the unknown driver type. */
    ID3D11Device *second = NULL;
    EXPECT(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &second, NULL, NULL) == E_INVALIDARG);
    EXPECT(!second);
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, &level, 1, D3D11_SDK_VERSION, &second, NULL, NULL) == E_INVALIDARG);
    EXPECT(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, &level, 1, D3D11_SDK_VERSION, &second, NULL, NULL) == S_OK);
    EXPECT(refs((IUnknown *)adapter) == 3);
    IDXGIDevice *second_dxgi = NULL;
    IDXGIAdapter *second_adapter = NULL;
    EXPECT(second->lpVtbl->QueryInterface(second, &IID_IDXGIDevice, (void **)&second_dxgi) == S_OK);
    EXPECT(second_dxgi->lpVtbl->GetAdapter(second_dxgi, &second_adapter) == S_OK && second_adapter == adapter);
    second_adapter->lpVtbl->Release(second_adapter);
    second_dxgi->lpVtbl->Release(second_dxgi);

    /* Factories enumerate the target's adapter; the device adapter's parent is a factory. */
    IDXGIFactory1 *factory = NULL;
    EXPECT(CreateDXGIFactory2(2, &IID_IDXGIFactory1, (void **)&factory) == E_INVALIDARG && !factory);
    EXPECT(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory) == S_OK && factory);
    IDXGIFactory5 *factory5 = NULL;
    EXPECT(factory->lpVtbl->QueryInterface(factory, &IID_IDXGIFactory5, (void **)&factory5) == S_OK && (void *)factory5 == (void *)factory);
    BOOL tearing = TRUE;
    EXPECT(factory5->lpVtbl->CheckFeatureSupport(factory5, DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing)) == S_OK && tearing);
    EXPECT(factory5->lpVtbl->CheckFeatureSupport(factory5, DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing) + 1) ==
           DXGI_ERROR_INVALID_CALL);
    EXPECT(factory5->lpVtbl->CheckFeatureSupport(factory5, (DXGI_FEATURE)0x12345678, &tearing, sizeof(tearing)) == DXGI_ERROR_INVALID_CALL);
    factory5->lpVtbl->Release(factory5);
    IDXGIAdapter *enumerated = NULL;
    EXPECT(factory->lpVtbl->EnumAdapters(factory, 1, &enumerated) == DXGI_ERROR_NOT_FOUND && !enumerated);
    EXPECT(factory->lpVtbl->EnumAdapters(factory, 0, &enumerated) == S_OK && enumerated);
    DXGI_ADAPTER_DESC enumerated_desc;
    EXPECT(enumerated->lpVtbl->GetDesc(enumerated, &enumerated_desc) == S_OK);
    EXPECT(!memcmp(&enumerated_desc.AdapterLuid, &desc.AdapterLuid, sizeof(LUID)) && !memcmp(enumerated_desc.Description, desc.Description, 256));
    IDXGIFactory *parent_factory = NULL;
    EXPECT(enumerated->lpVtbl->GetParent(enumerated, &IID_IDXGIFactory, (void **)&parent_factory) == S_OK && (void *)parent_factory == (void *)factory);
    parent_factory->lpVtbl->Release(parent_factory);
    enumerated->lpVtbl->Release(enumerated);
    IDXGIFactory *implicit = NULL;
    EXPECT(adapter->lpVtbl->GetParent(adapter, &IID_IDXGIFactory, (void **)&implicit) == S_OK && implicit);
    implicit->lpVtbl->Release(implicit);

    /* Windows: tokens over CAMetalLayers, refused when forged, stale or not a CAMetalLayer. */
    void *layer = layer_metal(64, 48);
    HWND window = NULL, other = NULL;
    void *plain = layer_plain();
    EXPECT(tezhip_d3d11_window_from_layer(plain, &other) == E_INVALIDARG && !other);
    layer_release(plain);
    EXPECT(tezhip_d3d11_window_from_layer(layer, NULL) == E_POINTER);
    EXPECT(tezhip_d3d11_window_from_layer(layer, &window) == S_OK && window);
    EXPECT(tezhip_d3d11_window_release((HWND)(uintptr_t)0x1234) == DXGI_ERROR_INVALID_CALL);
    EXPECT(factory->lpVtbl->MakeWindowAssociation(factory, window, 0) == S_OK);
    HWND associated = NULL;
    EXPECT(factory->lpVtbl->GetWindowAssociation(factory, &associated) == S_OK && associated == window);

    /* A swap chain on the window, its size the layer's: one back buffer, windowed. */
    DXGI_SWAP_CHAIN_DESC sd = {
        .BufferDesc = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .RefreshRate = {60, 1}},
        .SampleDesc = {1, 0}, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 1,
        .OutputWindow = window, .Windowed = TRUE, .SwapEffect = DXGI_SWAP_EFFECT_DISCARD};
    IDXGISwapChain *swapchain = NULL;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    EXPECT(factory->lpVtbl->CreateSwapChain(factory, (IUnknown *)d, &sd, &swapchain) == DXGI_ERROR_INVALID_CALL && !swapchain);
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    EXPECT(factory->lpVtbl->CreateSwapChain(factory, (IUnknown *)d, &sd, &swapchain) == S_OK && swapchain);
    DXGI_SWAP_CHAIN_DESC got;
    EXPECT(swapchain->lpVtbl->GetDesc(swapchain, &got) == S_OK);
    EXPECT(got.BufferDesc.Width == 64 && got.BufferDesc.Height == 48 && got.OutputWindow == window && got.Windowed);
    EXPECT(got.BufferDesc.RefreshRate.Numerator == 60);
    ID3D11Texture2D *back_buffer = NULL;
    EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, 1, &IID_ID3D11Texture2D, (void **)&back_buffer) == DXGI_ERROR_INVALID_CALL && !back_buffer);
    EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&back_buffer) == S_OK && back_buffer);
    D3D11_TEXTURE2D_DESC back_desc;
    back_buffer->lpVtbl->GetDesc(back_buffer, &back_desc);
    EXPECT(back_desc.Width == 64 && back_desc.Height == 48 && back_desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM &&
           back_desc.BindFlags == D3D11_BIND_RENDER_TARGET);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)back_buffer, NULL, &rtv) == S_OK);
    EXPECT(tezhip_d3d11_window_release(window) == TEZHIP_E_BUSY);
    BOOL fullscreen = TRUE;
    EXPECT(swapchain->lpVtbl->SetFullscreenState(swapchain, TRUE, NULL) == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE);
    EXPECT(swapchain->lpVtbl->GetFullscreenState(swapchain, &fullscreen, NULL) == S_OK && !fullscreen);
    /* Buffers resize once the program holds none of them, a size of 0 taking the layer's. */
    EXPECT(swapchain->lpVtbl->ResizeBuffers(swapchain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0) == DXGI_ERROR_INVALID_CALL);
    rtv->lpVtbl->Release(rtv);
    back_buffer->lpVtbl->Release(back_buffer);
    layer_resize(layer, 32, 16);
    EXPECT(swapchain->lpVtbl->ResizeBuffers(swapchain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
    EXPECT(swapchain->lpVtbl->GetDesc(swapchain, &got) == S_OK && got.BufferDesc.Width == 32 && got.BufferDesc.Height == 16);
    IDXGIDevice *swapchain_device = NULL;
    EXPECT(swapchain->lpVtbl->GetDevice(swapchain, &IID_IDXGIDevice, (void **)&swapchain_device) == S_OK);
    swapchain_device->lpVtbl->Release(swapchain_device);
    /* It presents (tests/d3d11/present.c checks what). */
    EXPECT(swapchain->lpVtbl->Present(swapchain, 0, 0) == S_OK);
    EXPECT(swapchain->lpVtbl->Release(swapchain) == 0);
    EXPECT(tezhip_d3d11_window_release(window) == S_OK);
    EXPECT(tezhip_d3d11_window_release(window) == DXGI_ERROR_INVALID_CALL);
    layer_release(layer);
    EXPECT(factory->lpVtbl->Release(factory) == 0);

    /* The adapter outlives the devices made on it, and they release it. */
    EXPECT(d->lpVtbl->Release(d) == 0);
    EXPECT(second->lpVtbl->Release(second) == 0);
    EXPECT(refs((IUnknown *)adapter) == 1);
    EXPECT(adapter->lpVtbl->GetDesc(adapter, &desc) == S_OK);
    EXPECT(adapter->lpVtbl->Release(adapter) == 0);
    printf("dxgi: ok\n");
    return 0;
}
