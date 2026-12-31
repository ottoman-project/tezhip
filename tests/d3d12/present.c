/* DXGI swap chains on a D3D12 command queue, presenting into windowless
 * CAMetalLayers (tests/vulkan/layer.m), whose last presented drawable the test reads back:
 * - the blit effects refused (DXGI_ERROR_INVALID_CALL), as Direct3D 12 refuses them;
 * - every buffer a committed render target in the PRESENT state, the current index rotating with
 *   each Present, each frame's clear shown after the work executed before it;
 * - an R8G8B8A8 swap chain through the blit into B8G8R8A8, and SetSourceSize's region stretched;
 * - ResizeBuffers refused while the program holds a buffer, then new buffers from index 0, and
 *   ResizeBuffers1 taking the device's queues and refusing another device's;
 * - a waitable swap chain's object, GetDevice answering the queue, DXGI_PRESENT_TEST, the present
 *   count, D3D12CreateDevice taking Tezhip's adapter, and the adapter's LUID. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

void *layer_metal(double width, double height);
void layer_release(void *layer);
unsigned long layer_vended(void *layer);
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height);

static ID3D12Device *d;
static ID3D12CommandQueue *q;
static ID3D12CommandAllocator *a;
static ID3D12GraphicsCommandList *l;
static ID3D12Fence *f;
static ID3D12DescriptorHeap *rtvs;
static UINT64 fenced;

/* Waits for the queue's work. */
static int finish(void) {
    EXPECT(ID3D12CommandQueue_Signal(q, f, ++fenced) == S_OK);
    EXPECT(ID3D12Fence_SetEventOnCompletion(f, fenced, NULL) == S_OK);
    return 0;
}

/* Clears `buffer` to `color` on the queue, between transitions out of and back to PRESENT. */
static int clear(ID3D12Resource *buffer, const float color[4]) {
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(rtvs);
    ID3D12Device_CreateRenderTargetView(d, buffer, NULL, rtv);
    EXPECT(ID3D12CommandAllocator_Reset(a) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Reset(l, a, NULL) == S_OK);
    D3D12_RESOURCE_BARRIER barrier = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                      .Transition = {buffer, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_PRESENT,
                                                     D3D12_RESOURCE_STATE_RENDER_TARGET}};
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, rtv, color, 0, NULL);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &barrier);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    ID3D12CommandQueue_ExecuteCommandLists(q, 1, (ID3D12CommandList **)&l);
    return 0;
}

/* Every pixel of the layer's last drawable, `width` by `height`, holds `expected` (B, G, R, A). */
static int shows(void *layer, const uint8_t expected[4], uint32_t width, uint32_t height) {
    static uint8_t pixels[4 * 64 * 64];
    EXPECT(layer_presented(layer, pixels, width, height) == 0);
    for (uint32_t i = 0; i < width * height; i++) {
        if (memcmp(pixels + 4 * i, expected, 4)) {
            fprintf(stderr, "pixel %u: %02x %02x %02x %02x, expected %02x %02x %02x %02x\n", i, pixels[4 * i], pixels[4 * i + 1],
                    pixels[4 * i + 2], pixels[4 * i + 3], expected[0], expected[1], expected[2], expected[3]);
            return 1;
        }
    }
    return 0;
}

/* Clears the current buffer to `color`, presents it, and checks the layer shows `expected`. */
static int present_color(IDXGISwapChain3 *swapchain, void *layer, const float color[4], const uint8_t expected[4], uint32_t width,
                         uint32_t height) {
    UINT index = swapchain->lpVtbl->GetCurrentBackBufferIndex(swapchain);
    ID3D12Resource *buffer = NULL;
    EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, index, &IID_ID3D12Resource, (void **)&buffer) == S_OK);
    EXPECT(!clear(buffer, color));
    ID3D12Resource_Release(buffer);
    unsigned long before = layer_vended(layer);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 1, 0) == S_OK);
    EXPECT(!finish());
    EXPECT(layer_vended(layer) == before + 1);
    return shows(layer, expected, width, height);
}

static IDXGISwapChain3 *make_swapchain(IDXGIFactory2 *factory, IUnknown *queue, HWND window, DXGI_FORMAT format, DXGI_SWAP_EFFECT effect,
                                       UINT count, UINT flags, HRESULT *status) {
    DXGI_SWAP_CHAIN_DESC1 desc = {.Width = 64, .Height = 64, .Format = format, .SampleDesc = {1, 0},
                                  .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = count, .SwapEffect = effect,
                                  .Flags = flags};
    IDXGISwapChain1 *made = NULL;
    *status = factory->lpVtbl->CreateSwapChainForHwnd(factory, queue, window, &desc, NULL, NULL, &made);
    if (*status != S_OK) return NULL;
    IDXGISwapChain3 *swapchain = NULL;
    if (made->lpVtbl->QueryInterface(made, &IID_IDXGISwapChain3, (void **)&swapchain) != S_OK) *status = E_NOINTERFACE;
    made->lpVtbl->Release(made);
    return swapchain;
}

int main(void) {
    IDXGIFactory2 *factory = NULL;
    EXPECT(CreateDXGIFactory2(0, &IID_IDXGIFactory2, (void **)&factory) == S_OK);
    IDXGIAdapter *adapter = NULL;
    EXPECT(factory->lpVtbl->EnumAdapters(factory, 0, &adapter) == S_OK);
    DXGI_ADAPTER_DESC adapter_desc;
    EXPECT(adapter->lpVtbl->GetDesc(adapter, &adapter_desc) == S_OK);
    /* Tezhip's adapter is taken; the device's LUID is the adapter's of its target. */
    EXPECT(D3D12CreateDevice((IUnknown *)adapter, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    adapter->lpVtbl->Release(adapter);
    LUID luid = ID3D12Device_GetAdapterLuid(d);
    EXPECT((luid.LowPart & 0xffff0000) == 0x4b450000 && luid.HighPart == 0);
    D3D12_COMMAND_QUEUE_DESC qd = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q) == S_OK);
    EXPECT(ID3D12Device_CreateCommandAllocator(d, qd.Type, &IID_ID3D12CommandAllocator, (void **)&a) == S_OK);
    EXPECT(ID3D12Device_CreateCommandList(d, 0, qd.Type, a, NULL, &IID_ID3D12GraphicsCommandList, (void **)&l) == S_OK);
    EXPECT(ID3D12GraphicsCommandList_Close(l) == S_OK);
    EXPECT(ID3D12Device_CreateFence(d, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&f) == S_OK);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, .NumDescriptors = 1};
    EXPECT(ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtvs) == S_OK);

    void *layer = layer_metal(64, 64);
    EXPECT(layer);
    HWND window = NULL;
    EXPECT(tezhip_dxgi_window_from_layer(layer, &window) == S_OK);
    IUnknown *queue = (IUnknown *)q;
    HRESULT status = S_OK;

    /* Direct3D 12 presents with the flip effects alone. */
    EXPECT(!make_swapchain(factory, queue, window, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SWAP_EFFECT_DISCARD, 2, 0, &status) &&
           status == DXGI_ERROR_INVALID_CALL);
    EXPECT(!make_swapchain(factory, queue, window, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SWAP_EFFECT_SEQUENTIAL, 2, 0, &status) &&
           status == DXGI_ERROR_INVALID_CALL);

    /* Three buffers, each a 64 x 64 render target, the index rotating. */
    IDXGISwapChain3 *swapchain =
        make_swapchain(factory, queue, window, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SWAP_EFFECT_FLIP_DISCARD, 3, 0, &status);
    EXPECT(swapchain && status == S_OK);
    ID3D12Resource *buffers[3] = {NULL, NULL, NULL};
    for (UINT i = 0; i < 3; i++) {
        EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, i, &IID_ID3D12Resource, (void **)&buffers[i]) == S_OK);
        D3D12_RESOURCE_DESC rd = ID3D12Resource_GetDesc(buffers[i]);
        EXPECT(rd.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && rd.Width == 64 && rd.Height == 64 &&
               rd.Format == DXGI_FORMAT_B8G8R8A8_UNORM && (rd.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET));
        for (UINT k = 0; k < i; k++) EXPECT(buffers[k] != buffers[i]);
    }
    ID3D12Resource *beyond = NULL;
    EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, 3, &IID_ID3D12Resource, (void **)&beyond) == DXGI_ERROR_INVALID_CALL);
    /* Held buffers: ResizeBuffers refuses. */
    EXPECT(swapchain->lpVtbl->ResizeBuffers(swapchain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0) == DXGI_ERROR_INVALID_CALL);
    for (UINT i = 0; i < 3; i++) ID3D12Resource_Release(buffers[i]);
    const float colors[3][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}};
    const uint8_t shown[3][4] = {{0, 0, 0xff, 0xff}, {0, 0xff, 0, 0xff}, {0xff, 0, 0, 0xff}};
    for (UINT frame = 0; frame < 7; frame++) {
        EXPECT(swapchain->lpVtbl->GetCurrentBackBufferIndex(swapchain) == frame % 3);
        EXPECT(!present_color(swapchain, layer, colors[frame % 3], shown[frame % 3], 64, 64));
    }
    UINT count = 0;
    EXPECT(swapchain->lpVtbl->GetLastPresentCount(swapchain, &count) == S_OK && count == 7);
    /* DXGI_PRESENT_TEST presents nothing and keeps the index. */
    unsigned long vended = layer_vended(layer);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 0, DXGI_PRESENT_TEST) == S_OK);
    EXPECT(layer_vended(layer) == vended && swapchain->lpVtbl->GetCurrentBackBufferIndex(swapchain) == 1);
    /* GetDevice answers the queue. */
    ID3D12CommandQueue *given = NULL;
    EXPECT(swapchain->lpVtbl->GetDevice(swapchain, &IID_ID3D12CommandQueue, (void **)&given) == S_OK && given == q);
    ID3D12CommandQueue_Release(given);

    /* Many presents in a row, held to the frame latency, then new, smaller buffers from index 0. */
    for (UINT frame = 0; frame < 20; frame++) EXPECT(swapchain->lpVtbl->Present(swapchain, 0, 0) == S_OK);
    EXPECT(!finish());
    EXPECT(swapchain->lpVtbl->ResizeBuffers(swapchain, 2, 32, 32, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
    EXPECT(swapchain->lpVtbl->GetCurrentBackBufferIndex(swapchain) == 0);
    EXPECT(!present_color(swapchain, layer, colors[0], shown[0], 32, 32));
    EXPECT(swapchain->lpVtbl->GetCurrentBackBufferIndex(swapchain) == 1);
    /* ResizeBuffers1: the device's queues, one a buffer; another device's queue is refused. */
    ID3D12CommandQueue *second = NULL;
    EXPECT(ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&second) == S_OK);
    IUnknown *queues[2] = {queue, (IUnknown *)second};
    UINT masks[2] = {1, 1};
    EXPECT(swapchain->lpVtbl->ResizeBuffers1(swapchain, 2, 64, 64, DXGI_FORMAT_UNKNOWN, 0, masks, queues) == S_OK);
    EXPECT(!present_color(swapchain, layer, colors[1], shown[1], 64, 64));
    ID3D12Device *other = NULL;
    ID3D12CommandQueue *foreign = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&other) == S_OK);
    EXPECT(ID3D12Device_CreateCommandQueue(other, &qd, &IID_ID3D12CommandQueue, (void **)&foreign) == S_OK);
    queues[1] = (IUnknown *)foreign;
    EXPECT(swapchain->lpVtbl->ResizeBuffers1(swapchain, 2, 64, 64, DXGI_FORMAT_UNKNOWN, 0, masks, queues) == DXGI_ERROR_INVALID_CALL);
    ID3D12CommandQueue_Release(foreign);
    ID3D12Device_Release(other);
    ID3D12CommandQueue_Release(second);
    EXPECT(!finish());
    swapchain->lpVtbl->Release(swapchain);

    /* R8G8B8A8, through the blit into B8G8R8A8, and a region stretched to the window. */
    swapchain = make_swapchain(factory, queue, window, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, 2, 0, &status);
    EXPECT(swapchain && status == S_OK);
    EXPECT(!present_color(swapchain, layer, colors[0], shown[0], 64, 64));
    EXPECT(!present_color(swapchain, layer, colors[2], shown[2], 64, 64));
    EXPECT(swapchain->lpVtbl->SetSourceSize(swapchain, 16, 16) == S_OK);
    EXPECT(!present_color(swapchain, layer, colors[1], shown[1], 64, 64));
    EXPECT(!finish());
    swapchain->lpVtbl->Release(swapchain);

    /* A waitable swap chain: its object is signaled once (latency 1) before any present, then
     * again when a present completes. */
    swapchain = make_swapchain(factory, queue, window, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SWAP_EFFECT_FLIP_DISCARD, 2,
                               DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT, &status);
    EXPECT(swapchain && status == S_OK);
    HANDLE object = swapchain->lpVtbl->GetFrameLatencyWaitableObject(swapchain);
    EXPECT(object);
    EXPECT(tezhip_dxgi_wait_handle(object, 0) == 0);
    EXPECT(tezhip_dxgi_wait_handle(object, 0) == 0x102);
    EXPECT(!present_color(swapchain, layer, colors[2], shown[2], 64, 64));
    EXPECT(tezhip_dxgi_wait_handle(object, 5000) == 0);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 0, 0) == S_OK);
    EXPECT(tezhip_dxgi_wait_handle(object, 5000) == 0);
    EXPECT(!finish());
    swapchain->lpVtbl->Release(swapchain);
    EXPECT(tezhip_dxgi_close_handle(object));

    EXPECT(tezhip_dxgi_window_release(window) == S_OK);
    layer_release(layer);
    factory->lpVtbl->Release(factory);
    ID3D12DescriptorHeap_Release(rtvs);
    ID3D12Fence_Release(f);
    ID3D12GraphicsCommandList_Release(l);
    ID3D12CommandAllocator_Release(a);
    ID3D12CommandQueue_Release(q);
    EXPECT(ID3D12Device_Release(d) == 0);
    return 0;
}
