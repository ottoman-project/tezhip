/* DXGI fullscreen in a Win32 program's window, for window.c and window12.c, once window.h and their clear_present are there:
 * - the window covers its monitor without its frame, frames of any size fill it, and windowed again it is as and where it was;
 * - the window's procedure, called meanwhile, finds the new state and cannot change it again;
 * - ResizeTarget gives a window its client area; a child window and an output without fullscreen are refused;
 * - a swap chain made fullscreen, and gone while it is;
 * - with `modes`, one that may switch modes takes the display to its buffers' size, ResizeTarget to another, and both end with it. */
#pragma once

#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

int TEZHIP_WINAPI GetWindowRect(HWND, RECT *);
#ifdef __i386__
intptr_t TEZHIP_WINAPI GetWindowLongW(HWND, int);
#define GetWindowLongPtrW GetWindowLongW
#else
intptr_t GetWindowLongPtrW(HWND, int);
#endif

static IDXGISwapChain1 *asked;
static int answers, wrong, expected_state;

static intptr_t STDMETHODCALLTYPE asking(HWND window, uint32_t message, uintptr_t w, intptr_t l) {
    if (message == 5 && asked) {        /* WM_SIZE */
        BOOL state = -1;
        if (asked->lpVtbl->SetFullscreenState(asked, !expected_state, NULL) != (HRESULT)0x087a0008) wrong++;
        if (asked->lpVtbl->GetFullscreenState(asked, &state, NULL) != S_OK || state != expected_state) wrong++;
        answers++;
    }
    return DefWindowProcW(window, message, w, l);
}

static int covers(HWND window, int width, int height) {
    RECT r;
    EXPECT(GetClientRect(window, &r) && r.right == width && r.bottom == height);
    EXPECT(GetWindowRect(window, &r) && r.left == 0 && r.top == 0 && r.right == width && r.bottom == height);
    EXPECT(!(GetWindowLongPtrW(window, -16) & 0x00c40000));
    return 0;
}

static int as_before(HWND window, intptr_t style, RECT place) {
    RECT r;
    pump(100);
    EXPECT(GetWindowLongPtrW(window, -16) == style);
    EXPECT(GetWindowRect(window, &r) && r.left == place.left && r.top == place.top && r.right == place.right && r.bottom == place.bottom);
    return 0;
}

static int fills(IDXGISwapChain1 *chain, HWND window, int width, int height, uint32_t color) {
    for (int i = 0; i < 5; i++) EXPECT(!clear_present(chain, color, 1));
    SHOWS(window, window, 2, 2, color);
    SHOWS(window, window, 2, height - 3, color);
    SHOWS(window, window, width - 3, height / 2, color);
    return 0;
}

static int fullscreen(IDXGIFactory2 *factory, IUnknown *device, int modes) {
    static const uint16_t name[] = L"Tezhip fullscreen";
    void *instance = GetModuleHandleW(NULL);
    WindowClass klass = {.size = sizeof(klass), .procedure = asking, .instance = instance, .name = name};
    int (TEZHIP_WINAPI *metric)(int) = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetrics");
    EXPECT(metric && RegisterClassExW(&klass));
    const int width = metric(0), height = metric(1);
    HWND window = CreateWindowExW(0, name, name, 0x00cf0000, 130, 150, 480, 360, NULL, NULL, instance, NULL);
    EXPECT(window);
    ShowWindow(window, 5);
    pump(100);
    const intptr_t style = GetWindowLongPtrW(window, -16);
    RECT place, r;
    EXPECT(GetWindowRect(window, &place));

    DXGI_SWAP_CHAIN_DESC1 desc = {.Width = 320, .Height = 200, .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = {1, 0},
        .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
    IDXGISwapChain1 *chain = NULL;
    IDXGIOutput *output = NULL, *on = NULL;
    BOOL state = TRUE;
    DXGI_SWAP_CHAIN_DESC old;
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC whole;
    EXPECT(factory->lpVtbl->CreateSwapChainForHwnd(factory, device, window, &desc, NULL, NULL, &chain) == S_OK);
    EXPECT(chain->lpVtbl->GetFullscreenState(chain, &state, &on) == S_OK && !state && !on);
    EXPECT(chain->lpVtbl->GetContainingOutput(chain, &output) == S_OK);
    EXPECT(chain->lpVtbl->SetFullscreenState(chain, FALSE, output) == DXGI_ERROR_INVALID_CALL);
    EXPECT(chain->lpVtbl->SetFullscreenState(chain, FALSE, NULL) == S_OK);
    EXPECT(!fills(chain, window, 400, 300, 0x3399ff));

    asked = chain, expected_state = 1;
    EXPECT(chain->lpVtbl->SetFullscreenState(chain, TRUE, NULL) == S_OK);
    EXPECT(answers > 0 && !wrong);
    asked = NULL;
    EXPECT(chain->lpVtbl->GetFullscreenState(chain, &state, &on) == S_OK && state && on);
    DXGI_OUTPUT_DESC a, b;
    EXPECT(on->lpVtbl->GetDesc(on, &a) == S_OK && output->lpVtbl->GetDesc(output, &b) == S_OK && a.Monitor == b.Monitor);
    EXPECT(chain->lpVtbl->SetFullscreenState(chain, TRUE, on) == S_OK);
    on->lpVtbl->Release(on);
    output->lpVtbl->Release(output);
    EXPECT(chain->lpVtbl->GetDesc(chain, &old) == S_OK && !old.Windowed && old.BufferDesc.Width == 320);
    EXPECT(chain->lpVtbl->GetFullscreenDesc(chain, &whole) == S_OK && !whole.Windowed);
    EXPECT(metric(0) == width && metric(1) == height && !covers(window, width, height));
    pump(100);    /* An X server resizes the window once its events are read. */
    EXPECT(!fills(chain, window, width, height, 0x44aaee));
    /* A program that sizes its window as if it had its frame: the picture is the monitor's still, its right and bottom edges
     * where they were. */
    edge = 0xdd2211;
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 5; i++) EXPECT(!clear_present(chain, 0x1144cc, 1));
        SHOWS(window, window, width / 2, height / 2, 0x1144cc);
        SHOWS(window, window, width - width / 40 + 4, height / 2, 0xdd2211);
        SHOWS(window, window, width / 2, height - height / 40 + 5, 0xdd2211);
        if (!k) EXPECT(SetWindowPos(window, NULL, 0, 0, width + 8, height + 34, 0x14));
        pump(100);
    }
    edge = 0;
    EXPECT(SetWindowPos(window, NULL, 0, 0, width, height, 0x14) && !covers(window, width, height));
    EXPECT(chain->lpVtbl->ResizeBuffers(chain, 0, 0, 0, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
    EXPECT(chain->lpVtbl->GetDesc1(chain, &desc) == S_OK && desc.Width == (UINT)width && desc.Height == (UINT)height);
    EXPECT(!fills(chain, window, width, height, 0x22cc44));

    asked = chain, expected_state = 0, answers = 0;
    EXPECT(chain->lpVtbl->SetFullscreenState(chain, FALSE, NULL) == S_OK);
    EXPECT(answers > 0 && !wrong);
    asked = NULL;
    EXPECT(chain->lpVtbl->GetFullscreenState(chain, &state, NULL) == S_OK && !state);
    EXPECT(!as_before(window, style, place));
    DXGI_MODE_DESC mode = {.Width = 500, .Height = 310};
    EXPECT(chain->lpVtbl->ResizeTarget(chain, NULL) == DXGI_ERROR_INVALID_CALL && chain->lpVtbl->ResizeTarget(chain, &mode) == S_OK);
    EXPECT(GetClientRect(window, &r) && r.right == 500 && r.bottom == 310);
    EXPECT(GetWindowRect(window, &r) && r.left == place.left && r.top == place.top);
    pump(100);
    EXPECT(!fills(chain, window, 500, 310, 0xcc2288));
    EXPECT(GetWindowRect(window, &place));
    chain->lpVtbl->Release(chain);

    HWND child = CreateWindowExW(0, name, name, 0x50000000, 100, 60, 200, 120, window, NULL, instance, NULL);
    desc.Width = desc.Height = 0;
    EXPECT(factory->lpVtbl->CreateSwapChainForHwnd(factory, device, child, &desc, NULL, NULL, &chain) == S_OK);
    EXPECT(chain->lpVtbl->SetFullscreenState(chain, TRUE, NULL) == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE);
    EXPECT(chain->lpVtbl->GetFullscreenState(chain, &state, NULL) == S_OK && !state);
    chain->lpVtbl->Release(chain);
    DestroyWindow(child);

    /* Made fullscreen, and gone while it is. */
    whole = (DXGI_SWAP_CHAIN_FULLSCREEN_DESC){.Windowed = FALSE};
    desc.Width = 640, desc.Height = 480;
    EXPECT(factory->lpVtbl->CreateSwapChainForHwnd(factory, device, window, &desc, &whole, NULL, &chain) == S_OK);
    EXPECT(!covers(window, width, height) && metric(0) == width);
    pump(100);
    EXPECT(!fills(chain, window, width, height, 0x999933));
    chain->lpVtbl->Release(chain);
    EXPECT(!as_before(window, style, place));

    if (modes) {
        desc.Width = 640, desc.Height = 480, desc.Flags = 2;        /* DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH */
        EXPECT(factory->lpVtbl->CreateSwapChainForHwnd(factory, device, window, &desc, NULL, NULL, &chain) == S_OK);
        EXPECT(metric(0) == width && chain->lpVtbl->SetFullscreenState(chain, TRUE, NULL) == S_OK);
        pump(200);
        EXPECT(metric(0) == 640 && metric(1) == 480 && !covers(window, 640, 480));
        for (int i = 0; i < 5; i++) EXPECT(!clear_present(chain, 0x118844, 1));
        SHOWS(window, window, 320, 240, 0x118844);
        mode.Width = 800, mode.Height = 600;
        EXPECT(chain->lpVtbl->ResizeTarget(chain, &mode) == S_OK);
        pump(200);
        EXPECT(metric(0) == 800 && metric(1) == 600 && !covers(window, 800, 600));
        chain->lpVtbl->Release(chain);
        EXPECT(metric(0) == width && metric(1) == height && !as_before(window, style, place));
    }
    DestroyWindow(window);
    return 0;
}
