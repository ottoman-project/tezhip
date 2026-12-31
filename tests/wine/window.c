/* Direct3D 11 in a Win32 program's own windows under Wine, checked by what the
 * window server shows (window_host.m, argument 1):
 * - outputs, modes and the containing output from Windows' own monitors;
 * - a swap chain of size 0 takes the client area, which its frames fill to the corners;
 * - after the window is resized and moved, ResizeBuffers with 0 takes the new client area;
 * - a child window's swap chain shows over the child alone;
 * - presents to a minimized window, and a window destroyed before its swap chain;
 * - the frame latency waitable object is a real handle, and EnqueueSetEvent signals a real event;
 * - a second swap chain for the window once the first is gone, and no view left behind;
 * - fullscreen (fullscreen.h), and with argument "modes" other display modes. */
#include <tezhip/d3d11.h>
#include "window.h"

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

/* The color of the last fortieth of the buffer's width and height, when there is one: a picture reaching past the screen's edges shows less of it. */
static uint32_t edge;
static int edges(IDXGISwapChain1 *chain, D3D11_RECT band[2]) {
    DXGI_SWAP_CHAIN_DESC1 desc;
    EXPECT(chain->lpVtbl->GetDesc1(chain, &desc) == S_OK);
    const LONG w = (LONG)desc.Width, h = (LONG)desc.Height;
    band[0] = (D3D11_RECT){w - w / 40, 0, w, h}, band[1] = (D3D11_RECT){0, h - h / 40, w, h};
    return 0;
}
static int clear_present(IDXGISwapChain1 *chain, uint32_t color, UINT interval) {
    const float c[4] = {(color >> 16 & 255) / 255.f, (color >> 8 & 255) / 255.f, (color & 255) / 255.f, 1};
    ID3D11Texture2D *back = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(chain->lpVtbl->GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&back) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)back, NULL, &rtv) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, c);
    if (edge) {
        const float e[4] = {(edge >> 16 & 255) / 255.f, (edge >> 8 & 255) / 255.f, (edge & 255) / 255.f, 1};
        D3D11_RECT band[2];
        ID3D11DeviceContext1 *ctx1 = NULL;
        EXPECT(!edges(chain, band) && ctx->lpVtbl->QueryInterface(ctx, &IID_ID3D11DeviceContext1, (void **)&ctx1) == S_OK);
        ctx1->lpVtbl->ClearView(ctx1, (ID3D11View *)rtv, e, band, 2);
        ctx1->lpVtbl->Release(ctx1);
    }
    rtv->lpVtbl->Release(rtv);
    back->lpVtbl->Release(back);
    EXPECT(chain->lpVtbl->Present(chain, interval, 0) == S_OK);
    return 0;
}

#include "fullscreen.h"

int main(int count, char **arguments) {
    static const uint16_t name[] = L"Tezhip windows";
    EXPECT(count >= 2 && !open_eyes(arguments[1]));
    void *instance = GetModuleHandleW(NULL);
    WindowClass klass = {.size = sizeof(klass), .procedure = DefWindowProcW, .instance = instance, .name = name};
    EXPECT(RegisterClassExW(&klass));
    HWND window = CreateWindowExW(0, name, name, 0x00cf0000, 120, 140, 480, 360, NULL, NULL, instance, NULL);
    EXPECT(window);
    ShowWindow(window, 5);
    pump(50);

    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    IDXGIFactory2 *factory = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIOutput *output = NULL;
    EXPECT(CreateDXGIFactory1(&IID_IDXGIFactory2, (void **)&factory) == S_OK);
    EXPECT(factory->lpVtbl->EnumAdapters(factory, 0, &adapter) == S_OK);
    EXPECT(adapter->lpVtbl->EnumOutputs(adapter, 0, &output) == S_OK);
    DXGI_OUTPUT_DESC monitor;
    UINT modes = 0;
    EXPECT(output->lpVtbl->GetDesc(output, &monitor) == S_OK && monitor.Monitor && monitor.DesktopCoordinates.right > 0);
    EXPECT(output->lpVtbl->GetDisplayModeList(output, DXGI_FORMAT_R8G8B8A8_UNORM, 0, &modes, NULL) == S_OK && modes > 0);
    printf("output %dx%d, %u modes\n", (int)monitor.DesktopCoordinates.right, (int)monitor.DesktopCoordinates.bottom, modes);
    output->lpVtbl->Release(output);
    EXPECT(adapter->lpVtbl->EnumOutputs(adapter, 16, &output) == DXGI_ERROR_NOT_FOUND);

    /* The client area. */
    DXGI_SWAP_CHAIN_DESC1 desc = {.Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = {1, 0}, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
        .BufferCount = 2, .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
    IDXGISwapChain1 *chain = NULL;
    RECT r;
    EXPECT(factory->lpVtbl->CreateSwapChainForHwnd(factory, (IUnknown *)d, window, &desc, NULL, NULL, &chain) == S_OK);
    EXPECT(GetClientRect(window, &r) && chain->lpVtbl->GetDesc1(chain, &desc) == S_OK);
    EXPECT(desc.Width == (UINT)r.right && desc.Height == (UINT)r.bottom);
    EXPECT(chain->lpVtbl->GetContainingOutput(chain, &output) == S_OK);
    output->lpVtbl->Release(output);
    for (int i = 0; i < 5; i++) EXPECT(!clear_present(chain, 0x3399ff, 1));
    SHOWS(window, window, r.right / 2, r.bottom / 2, 0x3399ff);
    SHOWS(window, window, 1, 1, 0x3399ff);
    SHOWS(window, window, r.right - 2, 1, 0x3399ff);

    /* Resized and moved. */
    EXPECT(SetWindowPos(window, NULL, 200, 180, 700, 500, 0x14));
    pump(100);
    EXPECT(chain->lpVtbl->ResizeBuffers(chain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
    EXPECT(GetClientRect(window, &r) && chain->lpVtbl->GetDesc1(chain, &desc) == S_OK);
    EXPECT(r.right > 600 && desc.Width == (UINT)r.right && desc.Height == (UINT)r.bottom);
    for (int i = 0; i < 5; i++) EXPECT(!clear_present(chain, 0x22cc44, 1));
    SHOWS(window, window, 1, 1, 0x22cc44);
    SHOWS(window, window, r.right - 2, 1, 0x22cc44);
    SHOWS(window, window, r.right / 2, r.bottom - 20, 0x22cc44);

    HWND child = CreateWindowExW(0, name, name, 0x50000000, 100, 60, 200, 120, window, NULL, instance, NULL);
    IDXGISwapChain1 *inner = NULL;
    EXPECT(child);
    desc.Width = desc.Height = 0;
    EXPECT(factory->lpVtbl->CreateSwapChainForHwnd(factory, (IUnknown *)d, child, &desc, NULL, NULL, &inner) == S_OK);
    EXPECT(inner->lpVtbl->GetDesc1(inner, &desc) == S_OK && desc.Width == 200 && desc.Height == 120);
    for (int i = 0; i < 3; i++) EXPECT(!clear_present(inner, 0xff6600, 1));
    SHOWS(window, child, 1, 1, 0xff6600);
    SHOWS(window, child, 198, 118, 0xff6600);
    SHOWS(window, window, 97, 57, 0x22cc44);
    SHOWS(window, window, 303, 183, 0x22cc44);
    EXPECT(VIEWS(window, 2));
    DestroyWindow(child);
    inner->lpVtbl->Release(inner);
    EXPECT(VIEWS(window, 1));

    /* Minimized and back. */
    ShowWindow(window, 6);
    pump(300);
    EXPECT(!clear_present(chain, 0x000000, 0));
    ShowWindow(window, 9);
    pump(600);
    for (int i = 0; i < 3; i++) EXPECT(!clear_present(chain, 0x8040c0, 1));
    SHOWS(window, window, r.right / 2, r.bottom / 2, 0x8040c0);
    chain->lpVtbl->Release(chain);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Flush(ctx);
    EXPECT(VIEWS(window, 0));

    /* A second swap chain, waitable: one frame ahead, on a real handle. */
    IDXGISwapChain2 *second = NULL;
    desc.Width = desc.Height = 0;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    EXPECT(factory->lpVtbl->CreateSwapChainForHwnd(factory, (IUnknown *)d, window, &desc, NULL, NULL, &chain) == S_OK);
    EXPECT(chain->lpVtbl->QueryInterface(chain, &IID_IDXGISwapChain2, (void **)&second) == S_OK);
    void *ready = second->lpVtbl->GetFrameLatencyWaitableObject(second);
    EXPECT(ready);
    EXPECT(WaitForSingleObject(ready, 2000) == 0);
    EXPECT(WaitForSingleObject(ready, 50) == 0x102);
    for (int i = 0; i < 20; i++) {
        EXPECT(!clear_present(chain, 0x101010 * (uint32_t)(i % 10), 1));
        EXPECT(WaitForSingleObject(ready, 2000) == 0);
    }
    EXPECT(WaitForSingleObject(ready, 50) == 0x102);
    EXPECT(CloseHandle(ready));

    /* Events. */
    IDXGIDevice2 *dxgi = NULL;
    void *event = CreateEventW(NULL, 0, 0, NULL);
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_IDXGIDevice2, (void **)&dxgi) == S_OK);
    EXPECT(dxgi->lpVtbl->EnqueueSetEvent(dxgi, event) == S_OK);
    EXPECT(WaitForSingleObject(event, 2000) == 0);
    CloseHandle(event);
    dxgi->lpVtbl->Release(dxgi);

    /* The window goes first. */
    DestroyWindow(window);
    pump(50);
    EXPECT(!clear_present(chain, 0x123456, 0));
    second->lpVtbl->Release(second);
    chain->lpVtbl->Release(chain);
    EXPECT(!fullscreen(factory, (IUnknown *)d, count > 2 && !strcmp(arguments[2], "modes")));
    ctx->lpVtbl->ClearState(ctx);
    adapter->lpVtbl->Release(adapter);
    factory->lpVtbl->Release(factory);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    puts("windows ok");
    return 0;
}
