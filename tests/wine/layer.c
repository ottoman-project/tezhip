/* tests/vulkan/layer.m's functions for tests that run as Windows programs: calls into layer_host.m's library, which
 * TEZHIP_LAYER_HOST names (tests/wine/run.py). */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef __i386__
#define WINAPI __stdcall
#else
#define WINAPI
#endif
void *WINAPI GetModuleHandleW(const uint16_t *);
void *WINAPI GetProcAddress(void *, const char *);

typedef struct { uint16_t length, most; const uint16_t *text; } Name;
typedef struct { uint64_t layer; double width, height; uint64_t out, count; } Call;

static int call(uint32_t function, Call *arguments) {
    static int (WINAPI *dispatch)(uint64_t, uint32_t, void *);
    static uint64_t library[2];
    if (!dispatch) {
        static uint16_t wide[1024];
        size_t n = 0;
        for (const char *p = "\\??\\Z:"; *p; p++) wide[n++] = (uint16_t)*p;
        for (const char *p = getenv("TEZHIP_LAYER_HOST"); p && *p && n < 1023; p++) wide[n++] = *p == '/' ? '\\' : (uint16_t)*p;
        Name name = {(uint16_t)(2 * n), (uint16_t)(2 * n + 2), wide};
        void *nt = GetModuleHandleW(L"ntdll.dll");
        int (WINAPI *query)(void *, void *, uint32_t, void *, size_t, size_t *) = GetProcAddress(nt, "NtQueryVirtualMemory");
        void **pointer = GetProcAddress(nt, "__wine_unix_call_dispatcher");
        /* 1002: MemoryWineLoadUnixLibByName */
        if (!query || !pointer || query((void *)(intptr_t)-1, &name, 1002, library, sizeof(library), NULL)) {
            fprintf(stderr, "layer.c: TEZHIP_LAYER_HOST does not load\n");
            exit(3);
        }
        dispatch = *pointer;
    }
    return dispatch(library[1], function, arguments);
}

/* A layer is a pointer to its 64-bit address in 32-bit programs, as tezhip_d3d9_window_from_layer takes it there. */
#ifdef __i386__
static void *made(uint64_t layer) { uint64_t *p = malloc(sizeof *p); *p = layer; return p; }
static uint64_t of(void *layer) { return *(uint64_t *)layer; }
#else
static void *made(uint64_t layer) { return (void *)layer; }
static uint64_t of(void *layer) { return (uint64_t)layer; }
#endif

void *layer_metal(double width, double height) { Call c = {.width = width, .height = height}; call(0, &c); return made(c.layer); }
void layer_resize(void *layer, double width, double height) { Call c = {.layer = of(layer), .width = width, .height = height}; call(1, &c); }
void *layer_plain(void) { Call c = {0}; call(2, &c); return made(c.layer); }
void layer_release(void *layer) { Call c = {.layer = of(layer)}; call(3, &c); }
unsigned long layer_vended(void *layer) { Call c = {.layer = of(layer)}; call(4, &c); return (unsigned long)c.count; }
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height) {
    Call c = {.layer = of(layer), .width = width, .height = height, .out = (uintptr_t)out};
    return call(5, &c);
}
