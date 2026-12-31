// Linked into the sample gate's programs built for Windows (tests/wine/samples.py), whose sources
// stay as they are: these definitions come before the import libraries', so the samples' own calls
// of the clock and of device creation arrive here.
//   TEZHIP_SAMPLES_FRAMES=N     quit after N frames (without it, until the window is closed).
//   TEZHIP_SAMPLES_CAPTURE=P    the last frame's back buffer written to P (binary PPM).
//   TEZHIP_SAMPLES_UNPACED=1    no waiting for the display; the frames' time is printed.
// With a frame count time counts frames, 16 ms each, as in the gate on macOS (compat/runtime.cpp).
#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
unsigned frames;
unsigned limit() { static const unsigned n = [] { const char *s = getenv("TEZHIP_SAMPLES_FRAMES"); return s ? (unsigned)atoi(s) : 0u; }(); return n; }
bool unpaced() { static const bool on = getenv("TEZHIP_SAMPLES_UNPACED") != nullptr; return on; }

template <class F> F real(const wchar_t *library, const char *name) { return (F)(void *)GetProcAddress(LoadLibraryW(library), name); }

ULONGLONG WINAPI ticks() {
    static const auto now = real<ULONGLONG(WINAPI *)()>(L"kernel32.dll", "GetTickCount64");
    return limit() ? 1000 + 16ull * frames : now();
}
DWORD WINAPI short_ticks() { return (DWORD)ticks(); }
BOOL WINAPI counter(LARGE_INTEGER *value) {
    static const auto now = real<BOOL(WINAPI *)(LARGE_INTEGER *)>(L"kernel32.dll", "QueryPerformanceCounter");
    static const auto rate = real<BOOL(WINAPI *)(LARGE_INTEGER *)>(L"kernel32.dll", "QueryPerformanceFrequency");
    if (!limit()) return now(value);
    LARGE_INTEGER per;
    rate(&per);
    value->QuadPart = per.QuadPart * (LONGLONG)ticks() / 1000;
    return TRUE;
}
double milliseconds() {
    static const auto now = real<BOOL(WINAPI *)(LARGE_INTEGER *)>(L"kernel32.dll", "QueryPerformanceCounter");
    LARGE_INTEGER value, per;
    now(&value);
    QueryPerformanceFrequency(&per);
    return value.QuadPart * 1e3 / per.QuadPart;
}

[[noreturn]] void fail(const char *what, HRESULT hr) {
    fprintf(stderr, "tezhip-samples: %s: 0x%08lx\n", what, (unsigned long)hr);
    ExitProcess(3);
}

void write_picture(const char *path, const unsigned char *data, UINT width, UINT height, size_t pitch, bool bgra) {
    std::vector<unsigned char> rgb((size_t)width * height * 3);
    for (UINT y = 0; y < height; y++)
        for (UINT x = 0; x < width; x++) {
            const unsigned char *p = data + (size_t)y * pitch + x * 4;
            unsigned char *q = &rgb[((size_t)y * width + x) * 3];
            q[0] = p[bgra ? 2 : 0], q[1] = p[1], q[2] = p[bgra ? 0 : 2];
        }
    FILE *file = fopen(path, "wb");
    if (!file) fail(path, E_FAIL);
    fprintf(file, "P6\n%u %u\n255\n", width, height);
    fwrite(rgb.data(), 1, rgb.size(), file);
    fclose(file);
}

ID3D12CommandQueue *queue12;  // the last swap chain's, for a Direct3D 12 program

// The back buffer about to be shown, copied on the program's own queue.
void capture12(IDXGISwapChain *chain, const char *path) {
    IDXGISwapChain3 *chain3;
    ID3D12Resource *back = nullptr, *copy = nullptr;
    ID3D12Device *device;
    ID3D12CommandAllocator *memory;
    ID3D12GraphicsCommandList *list;
    ID3D12Fence *fence;
    HRESULT hr = chain->QueryInterface(__uuidof(IDXGISwapChain3), (void **)&chain3);
    if (hr == S_OK) hr = chain->GetBuffer(chain3->GetCurrentBackBufferIndex(), __uuidof(ID3D12Resource), (void **)&back);
    if (hr != S_OK) fail("GetBuffer", hr);
    back->GetDevice(__uuidof(ID3D12Device), (void **)&device);
    D3D12_RESOURCE_DESC desc = back->GetDesc(), plain = {};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT place;
    UINT64 bytes;
    device->GetCopyableFootprints(&desc, 0, 1, 0, &place, nullptr, nullptr, &bytes);
    D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_READBACK};
    plain.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, plain.Width = bytes, plain.Height = plain.DepthOrArraySize = plain.MipLevels = 1;
    plain.SampleDesc.Count = 1, plain.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &plain, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), (void **)&copy);
    if (hr != S_OK) fail("readback buffer", hr);
    device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void **)&memory);
    hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, memory, nullptr, __uuidof(ID3D12GraphicsCommandList), (void **)&list);
    if (hr != S_OK) fail("command list", hr);
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Transition = {back, 0, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE};
    list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION from = {back, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, to = {copy, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    to.PlacedFootprint = place;
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    barrier.Transition = {back, 0, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT};
    list->ResourceBarrier(1, &barrier);
    if ((hr = list->Close()) != S_OK) fail("Close", hr);
    ID3D12CommandList *lists[] = {list};
    queue12->ExecuteCommandLists(1, lists);
    device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void **)&fence);
    queue12->Signal(fence, 1);
    if ((hr = fence->SetEventOnCompletion(1, nullptr)) != S_OK) fail("fence", hr);
    void *data;
    if ((hr = copy->Map(0, nullptr, &data)) != S_OK) fail("Map", hr);
    write_picture(path, (const unsigned char *)data, (UINT)desc.Width, desc.Height, place.Footprint.RowPitch, desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
    for (IUnknown *made : {(IUnknown *)fence, (IUnknown *)list, (IUnknown *)memory, (IUnknown *)copy, (IUnknown *)device, (IUnknown *)back, (IUnknown *)chain3}) made->Release();
}

void capture(IDXGISwapChain *chain, const char *path) {
    if (queue12) return capture12(chain, path);
    ID3D11Texture2D *back = nullptr, *plain = nullptr, *copy = nullptr;
    HRESULT hr = chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&back);
    if (hr != S_OK) fail("GetBuffer", hr);
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    back->GetDevice(&device);
    device->GetImmediateContext(&context);
    D3D11_TEXTURE2D_DESC d;
    back->GetDesc(&d);
    const bool bgra = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    if (!bgra && d.Format != DXGI_FORMAT_R8G8B8A8_UNORM && d.Format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) fail("back buffer format", d.Format);
    d.BindFlags = d.MiscFlags = 0;
    if (d.SampleDesc.Count > 1) {
        d.SampleDesc = {1, 0};
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        if ((hr = device->CreateTexture2D(&d, nullptr, &plain)) != S_OK) fail("resolve target", hr);
        context->ResolveSubresource(plain, 0, back, 0, d.Format);
        d.BindFlags = 0;
    }
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if ((hr = device->CreateTexture2D(&d, nullptr, &copy)) != S_OK) fail("staging texture", hr);
    context->CopyResource(copy, plain ? plain : back);
    D3D11_MAPPED_SUBRESOURCE map;
    if ((hr = context->Map(copy, 0, D3D11_MAP_READ, 0, &map)) != S_OK) fail("Map", hr);
    write_picture(path, (const unsigned char *)map.pData, d.Width, d.Height, map.RowPitch, bgra);
    context->Unmap(copy, 0);
    copy->Release();
    if (plain) plain->Release();
    back->Release();
    context->Release();
    device->Release();
}

template <class F> F patch(void *object, int slot, F now) {
    void **entry = *(void ***)object + slot;
    if (*entry == (void *)now) return nullptr;
    F before = (F)*entry;
    DWORD old;
    VirtualProtect(entry, sizeof(*entry), PAGE_READWRITE, &old);
    *entry = (void *)now;
    VirtualProtect(entry, sizeof(*entry), old, &old);
    return before;
}

typedef HRESULT(STDMETHODCALLTYPE *Present)(IDXGISwapChain *, UINT, UINT);
Present present_before;
HRESULT STDMETHODCALLTYPE present(IDXGISwapChain *chain, UINT interval, UINT flags) {
    static double begin;
    static unsigned from;
    if (flags & DXGI_PRESENT_TEST) return present_before(chain, interval, flags);
    const bool last = limit() && frames + 1 == limit();
    const char *path = getenv("TEZHIP_SAMPLES_CAPTURE");
    if (last && path) capture(chain, path);
    HRESULT hr = present_before(chain, unpaced() ? 0 : interval, flags);
    if (FAILED(hr)) fail("Present", hr);
    frames++;
    if (unpaced() && !begin && frames >= limit() / 10) begin = milliseconds(), from = frames;
    if (last) {
        if (unpaced()) fprintf(stderr, "tezhip-samples: %.4f ms a frame\n", (milliseconds() - begin) / (frames - from));
        PostQuitMessage(0);
    }
    return hr;
}
template <class T> void watch(T *chain) {
    if (Present before = patch(chain, 8, present)) present_before = before;
}

typedef HRESULT(STDMETHODCALLTYPE *Create)(IDXGIFactory *, IUnknown *, DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **);
typedef HRESULT(STDMETHODCALLTYPE *CreateForWindow)(IDXGIFactory2 *, IUnknown *, HWND, const DXGI_SWAP_CHAIN_DESC1 *,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *, IDXGIOutput *, IDXGISwapChain1 **);
Create create_before;
CreateForWindow window_before;
HRESULT STDMETHODCALLTYPE create(IDXGIFactory *factory, IUnknown *device, DXGI_SWAP_CHAIN_DESC *desc, IDXGISwapChain **out) {
    HRESULT hr = create_before(factory, device, desc, out);
    if (hr == S_OK) watch(*out), device->QueryInterface(__uuidof(ID3D12CommandQueue), (void **)&queue12);
    return hr;
}
HRESULT STDMETHODCALLTYPE create_for_window(IDXGIFactory2 *factory, IUnknown *device, HWND window, const DXGI_SWAP_CHAIN_DESC1 *desc,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *full, IDXGIOutput *output, IDXGISwapChain1 **out) {
    HRESULT hr = window_before(factory, device, window, desc, full, output, out);
    if (hr == S_OK) watch(*out), device->QueryInterface(__uuidof(ID3D12CommandQueue), (void **)&queue12);
    return hr;
}

void watch_factory() {
    const auto make = real<HRESULT(WINAPI *)(REFIID, void **)>(L"dxgi.dll", "CreateDXGIFactory1");
    IDXGIFactory2 *factory = nullptr;
    HRESULT hr = make(__uuidof(IDXGIFactory2), (void **)&factory);
    if (hr != S_OK) fail("CreateDXGIFactory1", hr);
    if (Create before = patch(factory, 10, create)) create_before = before;
    if (CreateForWindow before = patch(factory, 15, create_for_window)) window_before = before;
    factory->Release();
}
}  // namespace

extern "C" {
// The import's own symbol, whose name in 32-bit programs has the function's: _ before it, and its arguments' bytes after.
#ifdef _WIN64
#define IMPORT(name, bytes) __asm__("__imp_" #name)
#else
#define IMPORT(name, bytes) __asm__("__imp__" #name "@" #bytes)
#endif
extern void *const ticks_import IMPORT(GetTickCount64, 0);
extern void *const short_ticks_import IMPORT(GetTickCount, 0);
extern void *const counter_import IMPORT(QueryPerformanceCounter, 4);
void *const ticks_import = (void *)ticks;
void *const short_ticks_import = (void *)short_ticks;
void *const counter_import = (void *)counter;

HRESULT WINAPI D3D11CreateDevice(IDXGIAdapter *adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL *levels,
    UINT count, UINT version, ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context) {
    watch_factory();
    return real<PFN_D3D11_CREATE_DEVICE>(L"d3d11.dll", "D3D11CreateDevice")(adapter, type, software, flags, levels, count, version, device, level,
        context);
}
HRESULT WINAPI D3D12CreateDevice(IUnknown *adapter, D3D_FEATURE_LEVEL level, REFIID id, void **device) {
    watch_factory();
    return real<PFN_D3D12_CREATE_DEVICE>(L"d3d12.dll", "D3D12CreateDevice")(adapter, level, id, device);
}
HRESULT WINAPI D3D10CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D10_DRIVER_TYPE type, HMODULE software, UINT flags, UINT version,
    DXGI_SWAP_CHAIN_DESC *desc, IDXGISwapChain **chain, ID3D10Device **device) {
    HRESULT hr = real<decltype(&D3D10CreateDeviceAndSwapChain)>(L"d3d10.dll", "D3D10CreateDeviceAndSwapChain")(adapter, type, software, flags, version,
        desc, chain, device);
    if (hr == S_OK && chain && *chain) watch(*chain);
    return hr;
}
HRESULT WINAPI D3D11CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT count, UINT version, const DXGI_SWAP_CHAIN_DESC *desc, IDXGISwapChain **chain, ID3D11Device **device,
    D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context) {
    HRESULT hr = real<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(L"d3d11.dll", "D3D11CreateDeviceAndSwapChain")(adapter, type, software, flags,
        levels, count, version, desc, chain, device, level, context);
    if (hr == S_OK && chain && *chain) watch(*chain);
    return hr;
}
}
