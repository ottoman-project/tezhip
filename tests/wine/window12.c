/* Direct3D 12 in a Win32 program's own windows under Wine, checked by what the window server shows (window_host.m,
 * argument 1):
 * - a swap chain of size 0 on a command queue takes the client area, which its frames fill to the corners;
 * - after the window is resized and moved, ResizeBuffers with 0 takes the new client area, and is refused while a buffer is held;
 * - a child window's swap chain shows over the child alone; presents to a minimized window and a destroyed one;
 * - fences set Win32 events with no function registered, from the CPU and the GPU, and any or all of several fences do;
 * - the frame latency waitable object is a real handle;
 * - Direct3D 11 on 12 finds this d3d12.dll and draws on its device;
 * - fullscreen (fullscreen.h). */
#include <tezhip/d3d12.h>
#include <tezhip/d3d11on12.h>
#include "window.h"

static ID3D12Device *d;
static ID3D12CommandQueue *queue;
static ID3D12CommandAllocator *memory;
static ID3D12GraphicsCommandList *list;
static ID3D12DescriptorHeap *targets;
static ID3D12Fence *fence;
static UINT64 done;
static void *event;

static int finish(void) {
    EXPECT(ID3D12CommandQueue_Signal(queue, fence, ++done) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(fence, done, event) == S_OK);
    EXPECT(WaitForSingleObject(event, 5000) == 0);
    EXPECT(ID3D12Fence_GetCompletedValue(fence) >= done);
    return 0;
}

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
    ID3D12Resource *back = NULL;
    IDXGISwapChain3 *chain3 = NULL;
    EXPECT(chain->lpVtbl->QueryInterface(chain, &IID_IDXGISwapChain3, (void **)&chain3) == S_OK);
    EXPECT(chain->lpVtbl->GetBuffer(chain, chain3->lpVtbl->GetCurrentBackBufferIndex(chain3), &IID_ID3D12Resource, (void **)&back) == S_OK);
    chain3->lpVtbl->Release(chain3);
    D3D12_CPU_DESCRIPTOR_HANDLE view = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(targets);
    ID3D12Device_CreateRenderTargetView(d, back, NULL, view);
    EXPECT(ID3D12CommandAllocator_Reset(memory) == S_OK && ID3D12GraphicsCommandList_Reset(list, memory, NULL) == S_OK);
    D3D12_RESOURCE_BARRIER b = {.Transition = {back, 0, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET}};
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &b);
    ID3D12GraphicsCommandList_ClearRenderTargetView(list, view, c, 0, NULL);
    if (edge) {
        const float e[4] = {(edge >> 16 & 255) / 255.f, (edge >> 8 & 255) / 255.f, (edge & 255) / 255.f, 1};
        D3D12_RECT band[2];
        EXPECT(!edges(chain, band));
        ID3D12GraphicsCommandList_ClearRenderTargetView(list, view, e, 2, band);
    }
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET, b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &b);
    EXPECT(ID3D12GraphicsCommandList_Close(list) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)list};
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, lists);
    EXPECT(chain->lpVtbl->Present(chain, interval, 0) == S_OK);
    ID3D12Resource_Release(back);
    return finish();
}

static int on12(void) {
    ID3D11Device *d11 = NULL;
    ID3D11DeviceContext *context = NULL;
    ID3D11On12Device *both = NULL;
    ID3D12Resource *texture = NULL, *read = NULL;
    ID3D11Texture2D *wrapped = NULL;
    ID3D11RenderTargetView *view = NULL;
    IUnknown *queues[] = {(IUnknown *)queue};
    EXPECT(D3D11On12CreateDevice((IUnknown *)d, 0, NULL, 0, queues, 1, 0, &d11, &context, NULL) == S_OK);
    EXPECT(d11->lpVtbl->QueryInterface(d11, &IID_ID3D11On12Device, (void **)&both) == S_OK);
    D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = 16, .Height = 16, .DepthOrArraySize = 1, .MipLevels = 1,
        .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}, .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    EXPECT(ID3D12Device_CreateCommittedResource(d, &heap, 0, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL, &IID_ID3D12Resource, (void **)&texture) == S_OK);
    D3D11_RESOURCE_FLAGS flags = {.BindFlags = D3D11_BIND_RENDER_TARGET};
    EXPECT(both->lpVtbl->CreateWrappedResource(both, (IUnknown *)texture, &flags, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE,
        &IID_ID3D11Texture2D, (void **)&wrapped) == S_OK);
    EXPECT(d11->lpVtbl->CreateRenderTargetView(d11, (ID3D11Resource *)wrapped, NULL, &view) == S_OK);
    ID3D11Resource *resources[] = {(ID3D11Resource *)wrapped};
    const float c[4] = {0.2f, 0.4f, 0.6f, 1};
    both->lpVtbl->AcquireWrappedResources(both, resources, 1);
    context->lpVtbl->ClearRenderTargetView(context, view, c);
    both->lpVtbl->ReleaseWrappedResources(both, resources, 1);
    context->lpVtbl->Flush(context);

    D3D12_HEAP_PROPERTIES back = {.Type = D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC bytes = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 256 * 16, .Height = 1, .DepthOrArraySize = 1, .MipLevels = 1,
        .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    EXPECT(ID3D12Device_CreateCommittedResource(d, &back, 0, &bytes, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&read) == S_OK);
    EXPECT(ID3D12CommandAllocator_Reset(memory) == S_OK && ID3D12GraphicsCommandList_Reset(list, memory, NULL) == S_OK);
    D3D12_TEXTURE_COPY_LOCATION from = {.pResource = texture}, to = {.pResource = read, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
        .PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, 16, 16, 1, 256}}};
    ID3D12GraphicsCommandList_CopyTextureRegion(list, &to, 0, 0, 0, &from, NULL);
    EXPECT(ID3D12GraphicsCommandList_Close(list) == S_OK);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)list};
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, lists);
    EXPECT(!finish());
    uint32_t *texels = NULL;
    EXPECT(ID3D12Resource_Map(read, 0, NULL, (void **)&texels) == S_OK);
    EXPECT(texels[0] == 0xff996633 && texels[64 * 15 + 15] == 0xff996633);
    ID3D12Resource_Release(read);
    view->lpVtbl->Release(view);
    wrapped->lpVtbl->Release(wrapped);
    ID3D12Resource_Release(texture);
    both->lpVtbl->Release(both);
    context->lpVtbl->Release(context);
    d11->lpVtbl->Release(d11);
    return 0;
}

#include "fullscreen.h"

int main(int count, char **arguments) {
    static const uint16_t name[] = L"Tezhip Direct3D 12 windows";
    EXPECT(count == 2 && !open_eyes(arguments[1]));
    void *instance = GetModuleHandleW(NULL);
    WindowClass klass = {.size = sizeof(klass), .procedure = DefWindowProcW, .instance = instance, .name = name};
    EXPECT(RegisterClassExW(&klass));
    HWND window = CreateWindowExW(0, name, name, 0x00cf0000, 160, 180, 480, 360, NULL, NULL, instance, NULL);
    EXPECT(window);
    ShowWindow(window, 5);
    pump(50);

    EXPECT(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&d) == S_OK);
    D3D12_COMMAND_QUEUE_DESC direct = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT, .Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &direct, &IID_ID3D12CommandQueue, (void **)&queue) == S_OK);
    EXPECT(ID3D12CommandQueue_GetDesc(queue).Priority == D3D12_COMMAND_QUEUE_PRIORITY_HIGH);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, direct.Type, &IID_ID3D12CommandAllocator, (void **)&memory) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, direct.Type, memory, NULL, &IID_ID3D12GraphicsCommandList, (void **)&list) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Close(list) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC views = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &views, &IID_ID3D12DescriptorHeap, (void **)&targets) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence) == S_OK);
    event = CreateEventW(NULL, 0, 0, NULL);

    /* Events: only once the value is there, from the CPU and from a queue. */
    EXPECT(ID3D12Fence_SetEventOnCompletion(fence, 1, event) == S_OK);
    EXPECT(WaitForSingleObject(event, 30) == 0x102);
    EXPECT(ID3D12Fence_Signal(fence, 1) == S_OK && WaitForSingleObject(event, 0) == 0);
    done = 1;
    for (int i = 0; i < 50; i++) EXPECT(!finish());
    ID3D12Device1 *d1 = NULL;
    ID3D12Fence *pair[2] = {fence};
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device1, (void **)&d1) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&pair[1]) == S_OK);
    const UINT64 wanted[2] = {done, 5};
    EXPECT(ID3D12Device1_SetEventOnMultipleFenceCompletion(d1, pair, wanted, 2, D3D12_MULTIPLE_FENCE_WAIT_FLAG_ANY, event) == S_OK);
    EXPECT(WaitForSingleObject(event, 2000) == 0);
    EXPECT(ID3D12Device1_SetEventOnMultipleFenceCompletion(d1, pair, wanted, 2, D3D12_MULTIPLE_FENCE_WAIT_FLAG_ALL, event) == S_OK);
    EXPECT(WaitForSingleObject(event, 30) == 0x102);
    EXPECT(ID3D12CommandQueue_Signal(queue, pair[1], 5) == S_OK && WaitForSingleObject(event, 2000) == 0);
    ID3D12Fence_Release(pair[1]);
    ID3D12Device1_Release(d1);

    /* The client area. */
    IDXGIFactory2 *factory = NULL;
    EXPECT(CreateDXGIFactory1(&IID_IDXGIFactory2, (void **)&factory) == S_OK);
    DXGI_SWAP_CHAIN_DESC1 desc = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
        .BufferCount = 3, .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
    IDXGISwapChain1 *chain = NULL;
    RECT r;
    EXPECT(factory->lpVtbl->CreateSwapChainForHwnd(factory, (IUnknown *)queue, window, &desc, NULL, NULL, &chain) == S_OK);
    EXPECT(GetClientRect(window, &r) && chain->lpVtbl->GetDesc1(chain, &desc) == S_OK);
    EXPECT(desc.Width == (UINT)r.right && desc.Height == (UINT)r.bottom);
    for (int i = 0; i < 5; i++) EXPECT(!clear_present(chain, 0x3399ff, 1));
    SHOWS(window, window, r.right / 2, r.bottom / 2, 0x3399ff);
    SHOWS(window, window, 1, 1, 0x3399ff);
    SHOWS(window, window, r.right - 2, 1, 0x3399ff);

    /* Resized and moved. */
    EXPECT(SetWindowPos(window, NULL, 200, 180, 700, 500, 0x14));
    pump(100);
    ID3D12Resource *held = NULL;
    EXPECT(chain->lpVtbl->GetBuffer(chain, 1, &IID_ID3D12Resource, (void **)&held) == S_OK);
    EXPECT(chain->lpVtbl->ResizeBuffers(chain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0) == DXGI_ERROR_INVALID_CALL);
    ID3D12Resource_Release(held);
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
    EXPECT(factory->lpVtbl->CreateSwapChainForHwnd(factory, (IUnknown *)queue, child, &desc, NULL, NULL, &inner) == S_OK);
    EXPECT(inner->lpVtbl->GetDesc1(inner, &desc) == S_OK && desc.Width == 200 && desc.Height == 120);
    for (int i = 0; i < 3; i++) EXPECT(!clear_present(inner, 0xff6600, 1));
    SHOWS(window, child, 1, 1, 0xff6600);
    SHOWS(window, child, 198, 118, 0xff6600);
    SHOWS(window, window, 97, 57, 0x22cc44);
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
    EXPECT(VIEWS(window, 0));

    /* A second swap chain, waitable: one frame ahead, on a real handle. */
    IDXGISwapChain2 *second = NULL;
    desc.Width = desc.Height = 0;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    EXPECT(factory->lpVtbl->CreateSwapChainForHwnd(factory, (IUnknown *)queue, window, &desc, NULL, NULL, &chain) == S_OK);
    EXPECT(chain->lpVtbl->QueryInterface(chain, &IID_IDXGISwapChain2, (void **)&second) == S_OK);
    void *ready = second->lpVtbl->GetFrameLatencyWaitableObject(second);
    EXPECT(ready && WaitForSingleObject(ready, 2000) == 0 && WaitForSingleObject(ready, 50) == 0x102);
    for (int i = 0; i < 20; i++) {
        EXPECT(!clear_present(chain, 0x101010 * (uint32_t)(i % 10), 1));
        EXPECT(WaitForSingleObject(ready, 2000) == 0);
    }
    EXPECT(WaitForSingleObject(ready, 50) == 0x102);
    EXPECT(CloseHandle(ready));

    EXPECT(!on12());
    EXPECT(!fullscreen(factory, (IUnknown *)queue, 0));

    /* The window goes first. */
    DestroyWindow(window);
    pump(50);
    EXPECT(!clear_present(chain, 0x123456, 0));
    second->lpVtbl->Release(second);
    chain->lpVtbl->Release(chain);
    factory->lpVtbl->Release(factory);
    CloseHandle(event);
    ID3D12Fence_Release(fence);
    ID3D12DescriptorHeap_Release(targets);
    ID3D12GraphicsCommandList_Release(list);
    ID3D12CommandAllocator_Release(memory);
    ID3D12CommandQueue_Release(queue);
    EXPECT(ID3D12Device_Release(d) == 0);
    puts("windows ok");
    return 0;
}
