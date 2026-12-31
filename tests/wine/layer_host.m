// tests/vulkan/layer.m's windowless layers for tests that run as Windows programs: the macOS half of layer.c.
#include "../vulkan/layer.m"

// What layer.c passes: a function's arguments, and its result in `layer` or `count`.
typedef struct { void *layer; double width, height; uint8_t *out; uint64_t count; } Call;

static int metal(void *raw) { Call *c = raw; @autoreleasepool { c->layer = layer_metal(c->width, c->height); } return 0; }
static int resize(void *raw) { Call *c = raw; layer_resize(c->layer, c->width, c->height); return 0; }
static int plain(void *raw) { Call *c = raw; c->layer = layer_plain(); return 0; }
static int release(void *raw) { Call *c = raw; layer_release(c->layer); return 0; }
static int vended(void *raw) { Call *c = raw; c->count = layer_vended(c->layer); return 0; }
static int presented(void *raw) {
    Call *c = raw;
    @autoreleasepool { return layer_presented(c->layer, c->out, (uint32_t)c->width, (uint32_t)c->height); }
}

__attribute__((visibility("default"))) int (*const __wine_unix_call_funcs[])(void *) = {metal, resize, plain, release, vended, presented};
/* (32-bit programs lay the arguments out alike: layer.c.) */
__attribute__((visibility("default"))) int (*const __wine_unix_call_wow64_funcs[])(void *) = {metal, resize, plain, release, vended, presented};
