/* What Tezhip presents into on Linux. A TezhipWindow stands where macOS programs pass a CAMetalLayer:
 * tezhip_dxgi_window_from_layer and its Direct3D 9 form take one, and so does eglCreateWindowSurface,
 * which also takes an X11 window's id. libtezhip_dxgi and libtezhip_gl export these. */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct TezhipWindow TezhipWindow;

/* A window of an X11 connection (xcb_connection_t *; XGetXCBConnection gives an Xlib Display's), or with
 * NULL of one Tezhip opens to $DISPLAY. The window and a given connection must outlive the result.
 * NULL when there is no such window. */
TezhipWindow *tezhip_window_xcb(void *connection, uint32_t window);
/* A Wayland surface (wl_display *, wl_surface *), whose size in pixels the program gives. */
TezhipWindow *tezhip_window_wayland(void *display, void *surface, uint32_t width, uint32_t height);
/* No window: presents complete and show nothing. */
TezhipWindow *tezhip_window_headless(uint32_t width, uint32_t height);
/* A Wayland or headless window's new size. */
void tezhip_window_resize(TezhipWindow *window, uint32_t width, uint32_t height);
/* Gives up the caller's reference; Tezhip keeps its own while it presents there. */
void tezhip_window_release(TezhipWindow *window);

#ifdef __cplusplus
}
#endif
