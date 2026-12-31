/* DXGI swap chains presenting into windowless CAMetalLayers (tests/vulkan/layer.m), whose last
 * presented drawable the test reads back:
 * - B8G8R8A8 back buffers presented as they are; R8G8B8A8 and R16G16B16A16_FLOAT ones through a
 *   blit into B8G8R8A8; multisampled ones resolved first;
 * - R10G10B10_XR_BIAS_A2_UNORM back buffers on Metal, cleared out of [0, 1] and presented clamped, their format
 *   displayable; refused on host Vulkan;
 * - presenting again after ResizeBuffers, at the new size;
 * - DXGI_PRESENT_TEST presenting nothing, an interval past 4 refused, the present count;
 * - many presents in a row, held to the device's frame latency;
 * - waitable swap chains (their objects, frame latency), threads asleep on them, and IDXGISwapChain2 to 4;
 * - SetSourceSize's region presented stretched to the window. */
#include <tezhip/d3d11.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

void *layer_metal(double width, double height);
void layer_resize(void *layer, double width, double height);
void layer_release(void *layer);
unsigned long layer_vended(void *layer);
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height);

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;

/* Waits for the device's submitted work. */
static int finish(void) {
    D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT, 0};
    ID3D11Query *event = NULL;
    BOOL done = 0;
    if (d->lpVtbl->CreateQuery(d, &qd, &event) != S_OK) return 1;
    ctx->lpVtbl->End(ctx, (ID3D11Asynchronous *)event);
    for (int i = 0; i < 10000000 && ctx->lpVtbl->GetData(ctx, (ID3D11Asynchronous *)event, &done, sizeof(done), 0) == S_FALSE; i++) {}
    event->lpVtbl->Release(event);
    return done ? 0 : 1;
}

/* Clears `swapchain`'s back buffer to `color`, presents it, and checks the layer's drawable,
 * `width` by `height`, holds `expected` (B, G, R, A bytes) at every pixel. */
/* Nonzero: the texel written over the whole buffer (UpdateSubresource) after its clear. */
static uint32_t uploaded_texel;

static int present_color(IDXGISwapChain *swapchain, void *layer, const float color[4], const uint8_t expected[4], uint32_t width,
                         uint32_t height) {
    ID3D11Texture2D *back = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&back) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)back, NULL, &rtv) == S_OK);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, color);
    if (uploaded_texel) {
        static uint32_t texels[64 * 64];
        for (uint32_t i = 0; i < width * height; i++) texels[i] = uploaded_texel;
        ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)back, 0, NULL, texels, width * 4, 0);
    }
    rtv->lpVtbl->Release(rtv);
    back->lpVtbl->Release(back);
    /* An earlier frame of the window may still be on its way to it (conversion/vulkan/sender.yugo). */
    EXPECT(!finish());
    unsigned long before = layer_vended(layer);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 1, 0) == S_OK);
    EXPECT(!finish());
    EXPECT(layer_vended(layer) == before + 1);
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

static int swapchain_test(IDXGIFactory1 *factory, DXGI_FORMAT format, DXGI_SWAP_EFFECT effect, UINT samples, const float color[4],
                          const uint8_t expected[4]) {
    void *layer = layer_metal(8, 4);
    HWND window = NULL;
    EXPECT(tezhip_d3d11_window_from_layer(layer, &window) == S_OK);
    DXGI_SWAP_CHAIN_DESC sd = {.BufferDesc = {.Format = format}, .SampleDesc = {samples, 0}, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
                               .BufferCount = samples > 1 ? 1 : 2, .OutputWindow = window, .Windowed = TRUE, .SwapEffect = effect};
    IDXGISwapChain *swapchain = NULL;
    EXPECT(factory->lpVtbl->CreateSwapChain(factory, (IUnknown *)d, &sd, &swapchain) == S_OK);
    if (present_color(swapchain, layer, color, expected, 8, 4)) return 1;
    /* Again after a resize, at the layer's new size. */
    layer_resize(layer, 16, 8);
    EXPECT(swapchain->lpVtbl->ResizeBuffers(swapchain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
    if (present_color(swapchain, layer, color, expected, 16, 8)) return 1;
    EXPECT(swapchain->lpVtbl->Release(swapchain) == 0);
    EXPECT(tezhip_d3d11_window_release(window) == S_OK);
    layer_release(layer);
    return 0;
}

#define WAIT_TIMEOUT_RESULT 0x102u
#define WAIT_FAILED_RESULT 0xffffffffu

/* A thread asleep in a wait without a limit. */
static void *sleeper(void *handle) { return (void *)(uintptr_t)tezhip_d3d11_wait_handle(handle, 0xffffffffu); }

static int sleep_on(pthread_t *thread, HANDLE handle) {
    EXPECT(pthread_create(thread, NULL, sleeper, handle) == 0);
    /* Long enough that it sleeps; each check holds as well if it does not yet. */
    struct timespec moment = {0, 20000000};
    nanosleep(&moment, NULL);
    return 0;
}

static int woke(pthread_t thread, uint32_t expected) {
    void *result = NULL;
    EXPECT(pthread_join(thread, &result) == 0);
    EXPECT((uint32_t)(uintptr_t)result == expected);
    return 0;
}

/* A swap chain made waitable (DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT): its object counts
 * from the swap chain's maximum frame latency, each wait taking one and each completed present
 * giving one back; each GetFrameLatencyWaitableObject gives a new handle of it, which the program
 * closes; it outlives the swap chain, signaling no more, until closed. With them, the
 * other calls of IDXGISwapChain2 to 4 and a swap chain not made waitable. */
static int waitable_test(IDXGIFactory1 *factory) {
    void *layer = layer_metal(8, 4);
    HWND window = NULL;
    EXPECT(tezhip_d3d11_window_from_layer(layer, &window) == S_OK);
    IDXGIFactory2 *factory2 = NULL;
    EXPECT(factory->lpVtbl->QueryInterface(factory, &IID_IDXGIFactory2, (void **)&factory2) == S_OK);
    DXGI_SWAP_CHAIN_DESC1 desc = {8, 4, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_STRETCH,
                                  DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_ALPHA_MODE_UNSPECIFIED,
                                  DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING};
    IDXGISwapChain1 *swapchain1 = NULL;
    EXPECT(factory2->lpVtbl->CreateSwapChainForHwnd(factory2, (IUnknown *)d, window, &desc, NULL, NULL, &swapchain1) == S_OK);
    const IID *later[] = {&IID_IDXGISwapChain2, &IID_IDXGISwapChain3, &IID_IDXGISwapChain4};
    for (int k = 0; k < 3; k++) {
        IUnknown *face = NULL;
        EXPECT(swapchain1->lpVtbl->QueryInterface(swapchain1, later[k], (void **)&face) == S_OK && (void *)face == (void *)swapchain1);
        face->lpVtbl->Release(face);
    }
    IDXGISwapChain4 *swapchain = NULL;
    EXPECT(swapchain1->lpVtbl->QueryInterface(swapchain1, &IID_IDXGISwapChain4, (void **)&swapchain) == S_OK);
    swapchain1->lpVtbl->Release(swapchain1);

    UINT latency = 0;
    EXPECT(swapchain->lpVtbl->GetMaximumFrameLatency(swapchain, &latency) == S_OK && latency == 1);
    EXPECT(swapchain->lpVtbl->SetMaximumFrameLatency(swapchain, 0) == DXGI_ERROR_INVALID_CALL);
    EXPECT(swapchain->lpVtbl->SetMaximumFrameLatency(swapchain, 17) == DXGI_ERROR_INVALID_CALL);
    /* Each call gives a new handle of the object, which the program closes, once. */
    HANDLE object = swapchain->lpVtbl->GetFrameLatencyWaitableObject(swapchain);
    HANDLE other = swapchain->lpVtbl->GetFrameLatencyWaitableObject(swapchain);
    EXPECT(object && other && other != object);
    EXPECT(tezhip_d3d11_close_handle(other) && !tezhip_d3d11_close_handle(other));
    EXPECT(tezhip_d3d11_wait_handle(other, 0) == 0xffffffffu);
    /* Latency 1: one wait at once; the next needs the first present, completed. */
    EXPECT(tezhip_d3d11_wait_handle(object, 0) == 0);
    EXPECT(tezhip_d3d11_wait_handle(object, 0) == WAIT_TIMEOUT_RESULT);
    EXPECT(tezhip_d3d11_wait_handle(object, 20) == WAIT_TIMEOUT_RESULT);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 0, 0) == S_OK);
    EXPECT(tezhip_d3d11_wait_handle(object, 5000) == 0);
    /* Latency 3: two waits more now (the first present is complete), then none until another. */
    EXPECT(swapchain->lpVtbl->SetMaximumFrameLatency(swapchain, 3) == S_OK);
    EXPECT(swapchain->lpVtbl->GetMaximumFrameLatency(swapchain, &latency) == S_OK && latency == 3);
    EXPECT(tezhip_d3d11_wait_handle(object, 0) == 0);
    EXPECT(tezhip_d3d11_wait_handle(object, 5000) == 0);
    EXPECT(tezhip_d3d11_wait_handle(object, 0) == WAIT_TIMEOUT_RESULT);
    /* A frame loop: present, then wait for the next frame's turn. */
    for (int i = 0; i < 20; i++) {
        EXPECT(swapchain->lpVtbl->Present(swapchain, i & 1, i & 1 ? 0 : DXGI_PRESENT_ALLOW_TEARING) == S_OK);
        EXPECT(tezhip_d3d11_wait_handle(object, 0xffffffffu) == 0);
    }
    /* A thread waiting for a present not made yet wakes at it, at a higher latency, and as its handle is closed. The loop left no turn. */
    pthread_t thread;
    EXPECT(tezhip_d3d11_wait_handle(object, 0) == WAIT_TIMEOUT_RESULT);
    EXPECT(sleep_on(&thread, object) == 0);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 0, 0) == S_OK);
    EXPECT(woke(thread, 0) == 0);
    EXPECT(sleep_on(&thread, object) == 0);
    EXPECT(swapchain->lpVtbl->SetMaximumFrameLatency(swapchain, 4) == S_OK);
    EXPECT(woke(thread, 0) == 0);
#ifndef _WIN32
    /* Windows' own handles leave this undefined. */
    HANDLE closed = swapchain->lpVtbl->GetFrameLatencyWaitableObject(swapchain);
    EXPECT(sleep_on(&thread, closed) == 0);
    EXPECT(tezhip_d3d11_close_handle(closed));
    EXPECT(woke(thread, WAIT_FAILED_RESULT) == 0);
#endif
    /* Tearing only at interval 0 (this swap chain allows it; the next does not). */
    EXPECT(swapchain->lpVtbl->Present(swapchain, 1, DXGI_PRESENT_ALLOW_TEARING) == DXGI_ERROR_INVALID_CALL);
    /* Handles Tezhip did not make. */
    EXPECT(tezhip_d3d11_wait_handle((HANDLE)(uintptr_t)0x1234, 0) == WAIT_FAILED_RESULT);
    EXPECT(!tezhip_d3d11_close_handle((HANDLE)(uintptr_t)0x1234));
    EXPECT(!tezhip_d3d11_close_handle(NULL));

    /* ResizeBuffers keeps the flag as made. */
    EXPECT(swapchain->lpVtbl->ResizeBuffers(swapchain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0) == DXGI_ERROR_INVALID_CALL);
    EXPECT(swapchain->lpVtbl->ResizeBuffers(swapchain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) == S_OK);
    EXPECT(swapchain->lpVtbl->ResizeBuffers1(swapchain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT,
                                             NULL, NULL) == S_OK);
    /* Presenting in sRGB only; HDR metadata taken; no transforms; buffer 0 is current. */
    UINT support = 0;
    EXPECT(swapchain->lpVtbl->CheckColorSpaceSupport(swapchain, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709, &support) == S_OK &&
           support == DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT);
    EXPECT(swapchain->lpVtbl->CheckColorSpaceSupport(swapchain, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, &support) == S_OK && support == 0);
    EXPECT(swapchain->lpVtbl->SetColorSpace1(swapchain, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709) == S_OK);
    EXPECT(swapchain->lpVtbl->SetColorSpace1(swapchain, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) == E_INVALIDARG);
    uint8_t hdr10[28] = {0};
    EXPECT(swapchain->lpVtbl->SetHDRMetaData(swapchain, DXGI_HDR_METADATA_TYPE_NONE, 0, NULL) == S_OK);
    EXPECT(swapchain->lpVtbl->SetHDRMetaData(swapchain, DXGI_HDR_METADATA_TYPE_HDR10, sizeof(hdr10), hdr10) == S_OK);
    EXPECT(swapchain->lpVtbl->SetHDRMetaData(swapchain, DXGI_HDR_METADATA_TYPE_HDR10, 4, hdr10) == E_INVALIDARG);
    DXGI_MATRIX_3X2_F matrix = {1, 0, 0, 1, 0, 0};
    EXPECT(swapchain->lpVtbl->SetMatrixTransform(swapchain, &matrix) == DXGI_ERROR_INVALID_CALL);
    EXPECT(swapchain->lpVtbl->GetCurrentBackBufferIndex(swapchain) == 0);

    /* The object outlives the swap chain, no longer signaling, until closed once. */
    EXPECT(swapchain->lpVtbl->Release(swapchain) == 0);
    EXPECT(tezhip_d3d11_wait_handle(object, 0) == WAIT_TIMEOUT_RESULT);
    EXPECT(tezhip_d3d11_close_handle(object));
    EXPECT(!tezhip_d3d11_close_handle(object));
    EXPECT(tezhip_d3d11_wait_handle(object, 0) == WAIT_FAILED_RESULT);

    /* A swap chain not made waitable has no object and no latency of its own. */
    desc.Flags = 0;
    EXPECT(factory2->lpVtbl->CreateSwapChainForHwnd(factory2, (IUnknown *)d, window, &desc, NULL, NULL, &swapchain1) == S_OK);
    EXPECT(swapchain1->lpVtbl->QueryInterface(swapchain1, &IID_IDXGISwapChain4, (void **)&swapchain) == S_OK);
    swapchain1->lpVtbl->Release(swapchain1);
    EXPECT(swapchain->lpVtbl->GetFrameLatencyWaitableObject(swapchain) == NULL);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 0, DXGI_PRESENT_ALLOW_TEARING) == DXGI_ERROR_INVALID_CALL);
    EXPECT(swapchain->lpVtbl->GetMaximumFrameLatency(swapchain, &latency) == DXGI_ERROR_INVALID_CALL);
    EXPECT(swapchain->lpVtbl->SetMaximumFrameLatency(swapchain, 2) == DXGI_ERROR_INVALID_CALL);
    EXPECT(swapchain->lpVtbl->Release(swapchain) == 0);
    factory2->lpVtbl->Release(factory2);
    EXPECT(tezhip_d3d11_window_release(window) == S_OK);
    layer_release(layer);
    return 0;
}

/* Flip presentation drops the context's binding of buffer 0. A program can release its view
 * and resize without clearing the rest of the output merger. Test presents and non-flips
 * preserve the binding. A caller's own reference still blocks the resize after a flip. */
static int resize_bound(IDXGIFactory1 *factory, DXGI_SWAP_EFFECT effect) {
    void *layer = layer_metal(8, 4);
    HWND window = NULL;
    EXPECT(tezhip_d3d11_window_from_layer(layer, &window) == S_OK);
    const int tearing = effect == DXGI_SWAP_EFFECT_FLIP_DISCARD;
    DXGI_SWAP_CHAIN_DESC sd = {.BufferDesc = {.Format = DXGI_FORMAT_B8G8R8A8_UNORM}, .SampleDesc = {1, 0},
                               .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = tearing ? 3 : 2, .OutputWindow = window,
                               .Windowed = TRUE, .SwapEffect = effect, .Flags = tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0};
    IDXGISwapChain *chain = NULL;
    EXPECT(factory->lpVtbl->CreateSwapChain(factory, (IUnknown *)d, &sd, &chain) == S_OK);
    ID3D11Texture2D *back = NULL, *other = NULL;
    ID3D11RenderTargetView *rt[2] = {NULL, NULL}, *bound[2] = {NULL, NULL};
    EXPECT(chain->lpVtbl->GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&back) == S_OK);
    D3D11_TEXTURE2D_DESC td = {8, 4, 1, 1, sd.BufferDesc.Format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &other) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)back, NULL, &rt[0]) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)other, NULL, &rt[1]) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 2, rt, NULL);
    EXPECT(chain->lpVtbl->Present(chain, 0, DXGI_PRESENT_TEST) == S_OK);
    EXPECT(chain->lpVtbl->Present(chain, 0, DXGI_PRESENT_DO_NOT_SEQUENCE) == S_OK);
    ctx->lpVtbl->OMGetRenderTargets(ctx, 2, bound, NULL);
    EXPECT(bound[0] == rt[0] && bound[1] == rt[1]);
    bound[0]->lpVtbl->Release(bound[0]);
    bound[1]->lpVtbl->Release(bound[1]);
    rt[0]->lpVtbl->Release(rt[0]);
    EXPECT(chain->lpVtbl->Present(chain, 0, tearing ? DXGI_PRESENT_ALLOW_TEARING : 0) == S_OK);
    EXPECT(chain->lpVtbl->ResizeBuffers(chain, 0, 16, 8, DXGI_FORMAT_UNKNOWN, sd.Flags) == DXGI_ERROR_INVALID_CALL);
    back->lpVtbl->Release(back);
    ctx->lpVtbl->OMGetRenderTargets(ctx, 2, bound, NULL);
    EXPECT(bound[1] == rt[1]);
    bound[1]->lpVtbl->Release(bound[1]);
    if (effect == DXGI_SWAP_EFFECT_DISCARD) {
        EXPECT(bound[0] == rt[0]);
        bound[0]->lpVtbl->Release(bound[0]);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 0, NULL, NULL);
    } else {
        EXPECT(!bound[0]);
    }
    layer_resize(layer, 16, 8);
    EXPECT(chain->lpVtbl->ResizeBuffers(chain, 0, 16, 8, DXGI_FORMAT_UNKNOWN, sd.Flags) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 0, NULL, NULL);
    rt[1]->lpVtbl->Release(rt[1]);
    other->lpVtbl->Release(other);
    const float red[4] = {1, 0, 0, 1};
    const uint8_t bgra[4] = {0, 0, 255, 255};
    EXPECT(!present_color(chain, layer, red, bgra, 16, 8));
    chain->lpVtbl->Release(chain);
    EXPECT(tezhip_d3d11_window_release(window) == S_OK);
    layer_release(layer);
    return 0;
}

/* SetSourceSize: the region of the buffer presented stretched to the window, reset by
 * ResizeBuffers. An 8x4 buffer, its left half red and right half green, presented from its left
 * 4x4 shows red across the window (but at its right edge, which filtering may tint). */
static int source_size_test(IDXGIFactory1 *factory) {
    void *layer = layer_metal(8, 4);
    HWND window = NULL;
    EXPECT(tezhip_d3d11_window_from_layer(layer, &window) == S_OK);
    DXGI_SWAP_CHAIN_DESC sd = {.BufferDesc = {.Format = DXGI_FORMAT_B8G8R8A8_UNORM}, .SampleDesc = {1, 0},
                               .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .OutputWindow = window, .Windowed = TRUE,
                               .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
    IDXGISwapChain *swapchain = NULL;
    IDXGISwapChain2 *swapchain2 = NULL;
    EXPECT(factory->lpVtbl->CreateSwapChain(factory, (IUnknown *)d, &sd, &swapchain) == S_OK);
    EXPECT(swapchain->lpVtbl->QueryInterface(swapchain, &IID_IDXGISwapChain2, (void **)&swapchain2) == S_OK);
    UINT width = 0, height = 0;
    EXPECT(swapchain2->lpVtbl->GetSourceSize(swapchain2, &width, &height) == S_OK && width == 8 && height == 4);
    EXPECT(swapchain2->lpVtbl->SetSourceSize(swapchain2, 0, 4) == E_INVALIDARG);
    EXPECT(swapchain2->lpVtbl->SetSourceSize(swapchain2, 9, 4) == E_INVALIDARG);
    EXPECT(swapchain2->lpVtbl->SetSourceSize(swapchain2, 4, 4) == S_OK);
    EXPECT(swapchain2->lpVtbl->GetSourceSize(swapchain2, &width, &height) == S_OK && width == 4 && height == 4);

    ID3D11Texture2D *back = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(swapchain->lpVtbl->GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&back) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)back, NULL, &rtv) == S_OK);
    const float green[4] = {0, 1, 0, 1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, green);
    uint32_t red[16];
    for (int k = 0; k < 16; k++) red[k] = 0xffff0000u; /* B8G8R8A8: red */
    D3D11_BOX left = {0, 0, 0, 4, 4, 1};
    ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)back, 0, &left, red, 16, 0);
    rtv->lpVtbl->Release(rtv);
    back->lpVtbl->Release(back);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 1, 0) == S_OK);
    EXPECT(!finish());
    uint8_t pixels[8 * 4 * 4];
    EXPECT(layer_presented(layer, pixels, 8, 4) == 0);
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 8; x++) {
            const uint8_t *p = pixels + (y * 8 + x) * 4;
            if (x < 6) EXPECT(p[2] == 255 && p[1] == 0 && p[0] == 0);
            else EXPECT(p[2] > p[1]);
        }
    }
    EXPECT(swapchain->lpVtbl->ResizeBuffers(swapchain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
    EXPECT(swapchain2->lpVtbl->GetSourceSize(swapchain2, &width, &height) == S_OK && width == 8 && height == 4);
    swapchain2->lpVtbl->Release(swapchain2);
    EXPECT(swapchain->lpVtbl->Release(swapchain) == 0);
    EXPECT(tezhip_d3d11_window_release(window) == S_OK);
    layer_release(layer);
    return 0;
}

int main(void) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    IDXGIFactory1 *factory = NULL;
    EXPECT(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory) == S_OK);

    const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 1};
    const uint8_t red_bgra[4] = {0, 0, 255, 255}, green_bgra[4] = {0, 255, 0, 255}, blue_bgra[4] = {255, 0, 0, 255};
    if (swapchain_test(factory, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SWAP_EFFECT_FLIP_DISCARD, 1, red, red_bgra)) return 1;
    if (swapchain_test(factory, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, 1, green, green_bgra)) return 1;
    if (swapchain_test(factory, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_SWAP_EFFECT_DISCARD, 1, blue, blue_bgra)) return 1;
    /* Multisampled back buffers resolve first: B8G8R8A8 and R8G8B8A8, 4 samples. */
    if (swapchain_test(factory, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_SWAP_EFFECT_DISCARD, 4, red, red_bgra)) return 1;
    if (swapchain_test(factory, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_SWAP_EFFECT_SEQUENTIAL, 4, green, green_bgra)) return 1;
    /* R10G10B10_XR_BIAS_A2_UNORM: extended range, (1.25, -0.5, 1) presented as magenta. */
    UINT xr = 0;
    EXPECT(d->lpVtbl->CheckFormatSupport(d, DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM, &xr) == S_OK);
    EXPECT(xr & D3D11_FORMAT_SUPPORT_DISPLAY && xr & D3D11_FORMAT_SUPPORT_RENDER_TARGET);
    const float wide[4] = {1.25f, -0.5f, 1, 1};
    const uint8_t magenta_bgra[4] = {255, 0, 255, 255};
    if (swapchain_test(factory, DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM, DXGI_SWAP_EFFECT_DISCARD, 1, wide, magenta_bgra)) return 1;
    /* Green uploaded, 384 the bias and 510 to 1 (red and blue alike, whose order Metal's format swaps). */
    uploaded_texel = 384u | 894u << 10 | 384u << 20 | 3u << 30;
    const float black[4] = {0, 0, 0, 1};
    if (swapchain_test(factory, DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM, DXGI_SWAP_EFFECT_DISCARD, 1, black, green_bgra)) return 1;
    uploaded_texel = 0;

    /* DXGI_PRESENT_TEST presents nothing; an interval past 4 is refused; the present count; many
     * presents in a row, with a frame latency of 1. */
    void *layer = layer_metal(8, 4);
    HWND window = NULL;
    EXPECT(tezhip_d3d11_window_from_layer(layer, &window) == S_OK);
    DXGI_SWAP_CHAIN_DESC sd = {.BufferDesc = {.Format = DXGI_FORMAT_B8G8R8A8_UNORM}, .SampleDesc = {1, 0},
                               .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .OutputWindow = window, .Windowed = TRUE,
                               .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
    IDXGISwapChain *swapchain = NULL;
    EXPECT(factory->lpVtbl->CreateSwapChain(factory, (IUnknown *)d, &sd, &swapchain) == S_OK);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 0, DXGI_PRESENT_TEST) == S_OK && layer_vended(layer) == 0);
    EXPECT(swapchain->lpVtbl->Present(swapchain, 5, 0) == DXGI_ERROR_INVALID_CALL);
    IDXGIDevice1 *dxgi = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_IDXGIDevice1, (void **)&dxgi) == S_OK);
    EXPECT(dxgi->lpVtbl->SetMaximumFrameLatency(dxgi, 1) == S_OK);
    dxgi->lpVtbl->Release(dxgi);
    for (int i = 0; i < 30; i++) EXPECT(swapchain->lpVtbl->Present(swapchain, i & 1, 0) == S_OK);
    IDXGISwapChain1 *swapchain1 = NULL;
    UINT count = 0;
    EXPECT(swapchain->lpVtbl->QueryInterface(swapchain, &IID_IDXGISwapChain1, (void **)&swapchain1) == S_OK);
    DXGI_PRESENT_PARAMETERS parameters = {0, NULL, NULL, NULL};
    EXPECT(swapchain1->lpVtbl->Present1(swapchain1, 1, 0, &parameters) == S_OK);
    EXPECT(swapchain1->lpVtbl->GetLastPresentCount(swapchain1, &count) == S_OK && count == 31);
    swapchain1->lpVtbl->Release(swapchain1);
    EXPECT(!finish());
    EXPECT(layer_vended(layer) == 31);
    EXPECT(swapchain->lpVtbl->Release(swapchain) == 0);
    EXPECT(tezhip_d3d11_window_release(window) == S_OK);
    layer_release(layer);
    if (waitable_test(factory)) return 1;
    if (resize_bound(factory, DXGI_SWAP_EFFECT_FLIP_DISCARD) || resize_bound(factory, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL) ||
        resize_bound(factory, DXGI_SWAP_EFFECT_DISCARD)) return 1;
    if (source_size_test(factory)) return 1;
    factory->lpVtbl->Release(factory);
    ctx->lpVtbl->Release(ctx);
    printf("present: ok\n");
    return 0;
}
