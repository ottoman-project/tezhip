/* window.c's eyes on Linux, as window_host.m is on a Mac: what the X server shows where the program's window is. Wine loads
 * this library into the program's process (window.h). Under tests/wine/run.py --made the server is an Xvfb of its own. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <xcb/composite.h>
#include <xcb/xcb.h>

typedef struct { uint64_t root; int32_t x, y; uint32_t color, views; } Shown;   /* Windows' screen coordinates; B8G8R8 */

typedef struct { uint64_t window; uint32_t width, height; uint64_t out; } Capture;             /* layer_windows.c's */
static xcb_connection_t *server;

static int shown(void *raw) {
    Shown *args = raw;
    if (!server) server = xcb_connect(NULL, NULL);
    if (xcb_connection_has_error(server)) return 1;
    xcb_window_t screen = xcb_setup_roots_iterator(xcb_get_setup(server)).data->root;
    /* The screen's pixels, not the window's: what lies over the window counts, as it would to a person. */
    xcb_get_image_reply_t *image = xcb_get_image_reply(server,
        xcb_get_image(server, XCB_IMAGE_FORMAT_Z_PIXMAP, screen, (int16_t)args->x, (int16_t)args->y, 1, 1, ~0u), NULL);
    if (!image) return 2;
    const uint8_t *pixel = xcb_get_image_data(image);
    args->color = pixel[0] | pixel[1] << 8 | pixel[2] << 16;
    args->views = 0;
    free(image);
    return 0;
}

/* A window of its own storage: those of other tests lie over it, and a server keeps no covered pixels. */
static int keep(void *raw) {
    Capture *args = raw;
    if (!server) server = xcb_connect(NULL, NULL);
    if (xcb_connection_has_error(server)) return 1;
    xcb_composite_redirect_window(server, (xcb_window_t)args->window, XCB_COMPOSITE_REDIRECT_AUTOMATIC);
    xcb_flush(server);
    return 0;
}

static int captured(void *raw) {
    Capture *args = raw;
    xcb_get_image_reply_t *image = xcb_get_image_reply(server, xcb_get_image(server, XCB_IMAGE_FORMAT_Z_PIXMAP,
        (xcb_window_t)args->window, 0, 0, (uint16_t)args->width, (uint16_t)args->height, ~0u), NULL);
    if (!image) return 1;
    const size_t bytes = (size_t)args->width * args->height * 4;
    const int whole = (size_t)xcb_get_image_data_length(image) >= bytes;
    if (whole) memcpy((void *)(uintptr_t)args->out, xcb_get_image_data(image), bytes);
    free(image);
    return !whole;
}

__attribute__((visibility("default"))) int (*const __wine_unix_call_funcs[])(void *) = {shown, keep, captured};
__attribute__((visibility("default"))) int (*const __wine_unix_call_wow64_funcs[])(void *) = {shown, keep, captured};
