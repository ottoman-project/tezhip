/* Win32 windows for tests that check what the window server shows (window.c, window9.c), with window_host.m's library as
 * their eyes. In 32-bit programs too. Include a Tezhip header first. */
#pragma once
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

typedef struct { int32_t x, y; } Point;
typedef struct { void *window; uint32_t message; uintptr_t w; intptr_t l; uint32_t time; Point point; uint32_t rest[4]; } Message;
typedef struct {
    uint32_t size, style;
    intptr_t (STDMETHODCALLTYPE *procedure)(HWND, uint32_t, uintptr_t, intptr_t);
    int32_t extra[2];
    void *instance, *icon, *cursor, *background;
    const uint16_t *menu, *name;
    void *small;
} WindowClass;
typedef struct { uint16_t length, most; const uint16_t *text; } Name;
typedef struct { uint64_t root; int32_t x, y; uint32_t color, views; } Shown;

uint16_t TEZHIP_WINAPI RegisterClassExW(const WindowClass *);
HWND TEZHIP_WINAPI CreateWindowExW(uint32_t, const uint16_t *, const uint16_t *, uint32_t, int, int, int, int, HWND, void *, void *, void *);
int TEZHIP_WINAPI DestroyWindow(HWND);
int TEZHIP_WINAPI ShowWindow(HWND, int);
int TEZHIP_WINAPI SetWindowPos(HWND, HWND, int, int, int, int, uint32_t);
int TEZHIP_WINAPI GetClientRect(HWND, RECT *);
int TEZHIP_WINAPI ClientToScreen(HWND, Point *);
intptr_t TEZHIP_WINAPI DefWindowProcW(HWND, uint32_t, uintptr_t, intptr_t);
int TEZHIP_WINAPI PeekMessageW(Message *, HWND, uint32_t, uint32_t, uint32_t);
int TEZHIP_WINAPI TranslateMessage(const Message *);
intptr_t TEZHIP_WINAPI DispatchMessageW(const Message *);
void *TEZHIP_WINAPI GetModuleHandleW(const uint16_t *);
void *TEZHIP_WINAPI GetProcAddress(void *, const char *);
void *TEZHIP_WINAPI CreateEventW(void *, int, int, const uint16_t *);
uint32_t TEZHIP_WINAPI WaitForSingleObject(void *, uint32_t);
int TEZHIP_WINAPI CloseHandle(void *);
void TEZHIP_WINAPI Sleep(uint32_t);

static int (TEZHIP_WINAPI *dispatch)(uint64_t, uint32_t, void *);
static uint64_t eyes;

static void pump(uint32_t milliseconds) {
    for (uint32_t waited = 0; waited <= milliseconds; waited += 10) {
        Message m;
        while (PeekMessageW(&m, NULL, 0, 0, 1)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(10);
    }
}

static int open_eyes(const char *path) {
    static uint16_t wide[1024];
    size_t n = 0;
    for (const char *p = "\\??\\Z:"; *p; p++) wide[n++] = (uint16_t)*p;
    for (const char *p = path; *p && n < 1023; p++) wide[n++] = *p == '/' ? '\\' : (uint16_t)*p;
    Name name = {(uint16_t)(2 * n), (uint16_t)(2 * n + 2), wide};
    void *nt = GetModuleHandleW(L"ntdll.dll");
    int (TEZHIP_WINAPI *query)(void *, void *, uint32_t, void *, size_t, size_t *) = GetProcAddress(nt, "NtQueryVirtualMemory");
    void **pointer = GetProcAddress(nt, "__wine_unix_call_dispatcher");
    uint64_t out[2] = {0};
    EXPECT(query && pointer);
    EXPECT(query((void *)(intptr_t)-1, &name, 1002, out, sizeof(out), NULL) == 0);
    dispatch = *pointer, eyes = out[1];
    return 0;
}

/* Whether two colors are alike but for the rounding of a display's color space. */
static int near(uint32_t a, uint32_t b) {
    for (int k = 0; k < 24; k += 8) {
        int e = (int)(a >> k & 255) - (int)(b >> k & 255);
        if (e < -4 || e > 4) return 0;
    }
    return 1;
}

/* The color shown at (x, y) of `window`'s client area, once it is `expected` or 2 s have gone. */
static inline int shows(HWND root, HWND window, int x, int y, uint32_t expected, int line) {
    Shown s = {0};
    int status = 0;
    for (int i = 0; i < 40; i++) {
        Point p = {x, y};
        ClientToScreen(window, &p);
        s = (Shown){(uintptr_t)root, p.x, p.y, 0xffffffff, 0};
        status = dispatch(eyes, 0, &s);
        if (status == 0 && near(s.color, expected)) return 1;
        pump(50);
    }
    fprintf(stderr, "line %d: (%d, %d) shows %06x, not %06x (%u views, status %d)\n", line, x, y, s.color, expected, s.views, status);
    return 0;
}
#define SHOWS(root, window, x, y, color) EXPECT(shows(root, window, x, y, color, __LINE__))

static inline uint32_t views_in(HWND root) {
    Shown s = {(uintptr_t)root, 0, 0, 0, 0};
    pump(100);
    return dispatch(eyes, 0, &s) == 1 ? 99 : s.views;
}
/* A Mac's windows hold one of Tezhip's views for each swap chain; over Vulkan there are none to count. */
#ifdef HOST_LINUX
#define VIEWS(root, count) (views_in(root) == 0)
#else
#define VIEWS(root, count) (views_in(root) == (count))
#endif
