/* tests/vulkan/layer.m on Linux (tests/linux.py): a layer is a TezhipWindow, over an X11 window of
 * $DISPLAY where there is one, whose pixels are read back from the server; else a headless one.
 * The program exports vkGetInstanceProcAddr over the loader's, which Tezhip's Direct3D and GL libraries
 * find first, so the frames each window's host swapchains hand out are counted outside Tezhip. */
#define _GNU_SOURCE
#define VK_USE_PLATFORM_XCB_KHR
#include "tezhip/linux.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <dlfcn.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <xcb/composite.h>
#include <xcb/xcb.h>
#include <vulkan/vulkan.h>

static xcb_connection_t *connection;
static xcb_screen_t *screen;
/* The windows made: few a test. */
static struct { void *layer; xcb_window_t window; } made[64];

static xcb_window_t window_of(const void *layer) {
    for (int i = 0; i < 64; ++i) if (layer && made[i].layer == layer) return made[i].window;
    return 0;
}

/* Host surfaces and swapchains, by the window they show in, and the frames acquired of each window. */
static struct { uint64_t object; xcb_window_t window; } shown[512];
static atomic_int shown_count;
static struct { xcb_window_t window; atomic_ulong frames; } counted[64];
static atomic_int counted_count;
static xcb_window_t shown_in(uint64_t object) {
    for (int i = atomic_load(&shown_count) - 1; i >= 0; --i) if (i < 512 && shown[i].object == object) return shown[i].window;
    return 0;
}
static void show(uint64_t object, xcb_window_t window) {
    int i = atomic_load(&shown_count);
    if (i == 512) { fprintf(stderr, "linux_layer: too many swapchains\n"); abort(); }
    shown[i].object = object;
    shown[i].window = window;
    atomic_store(&shown_count, i + 1);
}

static PFN_vkGetInstanceProcAddr real_instance;
static PFN_vkGetDeviceProcAddr real_device;
static PFN_vkCreateXcbSurfaceKHR real_surface;
static PFN_vkCreateSwapchainKHR real_swapchain;
static PFN_vkAcquireNextImageKHR real_acquire;

static VkResult watch_surface(VkInstance instance, const VkXcbSurfaceCreateInfoKHR *info, const VkAllocationCallbacks *callbacks, VkSurfaceKHR *surface) {
    VkResult result = real_surface(instance, info, callbacks, surface);
    if (result == VK_SUCCESS) show((uint64_t)*surface, info->window);
    return result;
}
static VkResult watch_swapchain(VkDevice device, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *callbacks, VkSwapchainKHR *swapchain) {
    VkResult result = real_swapchain(device, info, callbacks, swapchain);
    if (result == VK_SUCCESS) show((uint64_t)*swapchain, shown_in((uint64_t)info->surface));
    return result;
}
static VkResult watch_acquire(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t *index) {
    VkResult result = real_acquire(device, swapchain, timeout, semaphore, fence, index);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) return result;
    xcb_window_t window = shown_in((uint64_t)swapchain);
    int count = atomic_load(&counted_count), i = 0;
    while (i < count && counted[i].window != window) ++i;
    if (i == 64) abort();
    if (i == count) { counted[i].window = window; atomic_store(&counted_count, count + 1); }
    atomic_fetch_add(&counted[i].frames, 1);
    return result;
}
/* The Vulkan tests' own calls: a surface of a layer as macOS makes one, and swapchains through the loader's exports. */
VKAPI_ATTR VkResult VKAPI_CALL vkCreateMetalSurfaceEXT(VkInstance instance, const void *input, const VkAllocationCallbacks *callbacks, VkSurfaceKHR *surface) {
    const struct { VkStructureType type; const void *next; VkFlags flags; const void *layer; } *info = input;
    VkXcbSurfaceCreateInfoKHR made_info = {.sType = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR, .connection = connection, .window = window_of(info->layer)};
    PFN_vkCreateXcbSurfaceKHR create = (PFN_vkCreateXcbSurfaceKHR)vkGetInstanceProcAddr(instance, "vkCreateXcbSurfaceKHR");
    return made_info.window && create ? create(instance, &made_info, callbacks, surface) : VK_ERROR_INITIALIZATION_FAILED;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *callbacks, VkSwapchainKHR *swapchain) {
    if (!real_swapchain) real_swapchain = (PFN_vkCreateSwapchainKHR)dlsym(RTLD_NEXT, "vkCreateSwapchainKHR");
    return watch_swapchain(device, info, callbacks, swapchain);
}
VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t *index) {
    if (!real_acquire) real_acquire = (PFN_vkAcquireNextImageKHR)dlsym(RTLD_NEXT, "vkAcquireNextImageKHR");
    return watch_acquire(device, swapchain, timeout, semaphore, fence, index);
}
#define WATCH(command, real, watch) if (!strcmp(name, command)) { real = (void *)found; return found ? (PFN_vkVoidFunction)watch : NULL; }
static PFN_vkVoidFunction watch_device(VkDevice device, const char *name) {
    PFN_vkVoidFunction found = real_device(device, name);
    WATCH("vkCreateSwapchainKHR", real_swapchain, watch_swapchain)
    WATCH("vkAcquireNextImageKHR", real_acquire, watch_acquire)
    return found;
}
__attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name) {
    if (!real_instance) real_instance = (PFN_vkGetInstanceProcAddr)dlsym(RTLD_NEXT, "vkGetInstanceProcAddr");
    PFN_vkVoidFunction found = real_instance(instance, name);
    WATCH("vkGetDeviceProcAddr", real_device, watch_device)
    WATCH("vkCreateXcbSurfaceKHR", real_surface, watch_surface)
    return found;
}


void *layer_metal(double width, double height) {
    if (!getenv("DISPLAY")) return tezhip_window_headless((uint32_t)width, (uint32_t)height);
    if (!connection) {
        connection = xcb_connect(NULL, NULL);
        if (xcb_connection_has_error(connection)) { fprintf(stderr, "linux_layer: no X server\n"); return NULL; }
        screen = xcb_setup_roots_iterator(xcb_get_setup(connection)).data;
    }
    xcb_window_t window = xcb_generate_id(connection);
    const uint32_t unmanaged = 1;
    xcb_create_window(connection, XCB_COPY_FROM_PARENT, window, screen->root, 0, 0, (uint16_t)width, (uint16_t)height, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, XCB_CW_OVERRIDE_REDIRECT, &unmanaged);
    /* Its own storage: windows of this and other tests lie over each other, and a server keeps no covered pixels. */
    xcb_composite_redirect_window(connection, window, XCB_COMPOSITE_REDIRECT_AUTOMATIC);
    xcb_map_window(connection, window);
    xcb_flush(connection);
    void *layer = tezhip_window_xcb(connection, window);
    for (int i = 0; layer && i < 64; ++i)
        if (!made[i].layer) { made[i].layer = layer; made[i].window = window; break; }
    return layer;
}

void layer_resize(void *layer, double width, double height) {
    const uint32_t size[2] = {(uint32_t)width, (uint32_t)height};
    xcb_window_t window = window_of(layer);
    if (window) {
        xcb_configure_window(connection, window, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, size);
        xcb_flush(connection);
    } else tezhip_window_resize(layer, size[0], size[1]);
}

/* Something that is no window. */
void *layer_plain(void) { return calloc(8, 32); }
void *not_a_layer(void) { return mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); }
void object_release(void *object) { munmap(object, 4096); }
/* The layer's X11 window, which EGL takes too. */
uint32_t layer_window(void *layer) { return window_of(layer); }

void layer_release(void *layer) {
    for (int i = 0; i < 64; ++i) if (layer && made[i].layer == layer) made[i].layer = NULL;
    tezhip_window_release(layer);
}

/* The frames its host swapchains have handed out. */
unsigned long layer_vended(void *layer) {
    xcb_window_t window = window_of(layer);
    for (int i = 0; window && i < atomic_load(&counted_count); ++i) if (counted[i].window == window) return atomic_load(&counted[i].frames);
    return 0;
}

/* What the server shows of the window's first `width` by `height` pixels, as B8G8R8A8. 0, or -1. */
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height) {
    xcb_window_t window = window_of(layer);
    if (!window) return -1;
    /* The server draws a frame some time after the queue is done with it. */
    nanosleep(&(struct timespec){0, 80000000}, NULL);
    xcb_get_image_reply_t *image = xcb_get_image_reply(connection, xcb_get_image(connection, XCB_IMAGE_FORMAT_Z_PIXMAP, window, 0, 0,
        (uint16_t)width, (uint16_t)height, ~0u), NULL);
    if (!image) return -1;
    int whole = xcb_get_image_data_length(image) >= (int)(width * height * 4);
    if (whole) memcpy(out, xcb_get_image_data(image), (size_t)width * height * 4);
    free(image);
    return whole ? 0 : -1;
}
