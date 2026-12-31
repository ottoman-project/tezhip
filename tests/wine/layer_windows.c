/* tests/vulkan/layer.m's functions for Windows programs over Vulkan (tests/wine/run.py --vulkan): a layer is the record
 * abi/windows_vulkan/host.windows.yugo makes of a window, here of a borderless one of the test's own, whose pixels
 * window_x11.c's library reads from the X server. TEZHIP_EYES names it. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <tezhip/d3d11.h>
#include "window.h"

void *TEZHIP_WINAPI GetProcessHeap(void);
void *TEZHIP_WINAPI HeapAlloc(void *, uint32_t, size_t);

/* From `magic` on it is host.windows.yugo's. A 32-bit program names a layer by the place of its address, as layer.c does. */
typedef struct { uint64_t address, magic, window; uint32_t references; } Layer;
typedef struct { uint64_t window; uint32_t width, height; uint64_t out; } Capture;
#ifdef _WIN64
static void *made(Layer *layer) { return &layer->magic; }
static Layer *of(void *layer) { return (Layer *)((char *)layer - 8); }
#else
static void *made(Layer *layer) { return layer; }
static Layer *of(void *layer) { return layer; }
#endif
static HWND window_of(void *layer) { return (HWND)(uintptr_t)of(layer)->window; }

static uint64_t server_window(void *layer) {
    void *(TEZHIP_WINAPI *property)(HWND, const uint16_t *) = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetPropW");
    return (uint64_t)(uintptr_t)property(window_of(layer), L"__wine_x11_whole_window");
}

void *layer_metal(double width, double height) {
    static const uint16_t name[] = L"Tezhip layer";
    static int ready;
    if (!ready) {
        WindowClass klass = {.size = sizeof(klass), .procedure = DefWindowProcW, .instance = GetModuleHandleW(NULL), .name = name};
        const char *path = getenv("TEZHIP_EYES");
        if (!RegisterClassExW(&klass) || !path || open_eyes(path)) { fprintf(stderr, "layer_windows.c: no windows, or no eyes\n"); exit(3); }
        ready = 1;
    }
    Layer *layer = HeapAlloc(GetProcessHeap(), 8, sizeof(*layer));
    /* WS_POPUP | WS_VISIBLE, WS_EX_NOACTIVATE. At the far corner of run.py's screen, all but its first pixels outside: wine_window
     * and its like look at the rest meanwhile. */
    HWND window = CreateWindowExW(0x08000000, name, name, 0x90000000, 1264, 1008, (int)width, (int)height, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!layer || !window) return NULL;
    pump(0);
    *layer = (Layer){(uintptr_t)&layer->magic, 0x776e647774657a68, (uintptr_t)window, 1};
    Capture keep = {.window = server_window(made(layer))};
    dispatch(eyes, 1, &keep);
    return made(layer);
}

void layer_resize(void *layer, double width, double height) {
    SetWindowPos(window_of(layer), NULL, 0, 0, (int)width, (int)height, 0x16);     /* not moved, raised or activated */
    pump(50);
}

/* Something that is no window. */
void *layer_plain(void) { return calloc(8, 32); }

/* The window stays: swap chains may still hold the record. */
void layer_release(void *layer) { __atomic_fetch_sub(&of(layer)->references, 1, __ATOMIC_ACQ_REL); }

/* What the server shows of the window's first `width` by `height` pixels, as B8G8R8A8. 0, or -1. */
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height) {
    /* Without DRI3, as on an Xvfb, NVIDIA's driver leaves a frame's last requests in Wine's connection to the server until
     * something else is sent there. Reading the screen's pixel does. */
    void *(TEZHIP_WINAPI *screen)(HWND) = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDC");
    uint32_t (TEZHIP_WINAPI *pixel)(void *, int, int) = GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "GetPixel");
    pump(80);
    pixel(screen(NULL), 0, 0);
    pump(80);
    Capture look = {server_window(layer), width, height, (uintptr_t)out};
    return dispatch(eyes, 2, &look) ? -1 : 0;
}
