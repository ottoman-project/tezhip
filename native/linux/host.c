/* Linux's part of what native/metal/host.mm does on macOS. Presentation: the windows include/tezhip/linux.h makes, the layer functions the
 * frontends call (native/metal/host.mm has macOS's), and the host Vulkan surface of a window.
 * libxcb is loaded when an X11 window is first used, so that nothing needs it otherwise. */
#define _GNU_SOURCE
#include "tezhip/linux.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define EXPORT __attribute__((visibility("default")))
enum { SYSTEM_HEADLESS, SYSTEM_XCB, SYSTEM_WAYLAND };
#define WINDOW_MAGIC 0x776e647774657a68ull

/* Each Tezhip library has its own copy of this file: the layout and the reference count are shared. */
struct TezhipWindow {
    uint64_t magic;
    atomic_uint references;
    uint32_t system;
    void *connection;
    void *surface;           /* wl_surface * */
    uint32_t window;         /* xcb_window_t */
    int owned;               /* the connection is Tezhip's own */
    TezhipWindow *next;      /* of the windows EGL opened by their ids */
    _Atomic uint64_t size;   /* width | height << 32, where the program gives it */
};

/* libxcb's calls and replies, declared here so that building needs no X11 headers. */
typedef struct { unsigned sequence; } Cookie;
typedef struct { uint8_t type, depth; uint16_t sequence; uint32_t length, root; int16_t x, y; uint16_t width, height, border; } Geometry;
static struct {
    void *(*connect)(const char *, int *);
    int (*has_error)(void *);
    void (*disconnect)(void *);
    Cookie (*get_geometry)(void *, uint32_t);
    Geometry *(*geometry_reply)(void *, Cookie, void **);
    int (*flush)(void *);
} xcb;
static pthread_once_t xcb_once = PTHREAD_ONCE_INIT;
static int xcb_ready;

static void load_xcb(void) {
    void *library = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!library) return;
    *(void **)&xcb.connect = dlsym(library, "xcb_connect");
    *(void **)&xcb.has_error = dlsym(library, "xcb_connection_has_error");
    *(void **)&xcb.disconnect = dlsym(library, "xcb_disconnect");
    *(void **)&xcb.get_geometry = dlsym(library, "xcb_get_geometry");
    *(void **)&xcb.geometry_reply = dlsym(library, "xcb_get_geometry_reply");
    *(void **)&xcb.flush = dlsym(library, "xcb_flush");
    xcb_ready = xcb.connect && xcb.has_error && xcb.disconnect && xcb.get_geometry && xcb.geometry_reply && xcb.flush;
}

static TezhipWindow *checked(const void *layer) {
    TezhipWindow *window = (TezhipWindow *)layer;
    return window && window->magic == WINDOW_MAGIC ? window : NULL;
}

static TezhipWindow *make(uint32_t system, uint32_t width, uint32_t height) {
    /* Mapped, not from the heap: a program's heap can lie below 4 GiB, and there an address could be an X11
     * window's id (tezhip_window_layer_open). */
    TezhipWindow *window = mmap(NULL, sizeof *window, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (window == MAP_FAILED) return NULL;
    window->magic = WINDOW_MAGIC;
    atomic_init(&window->references, 1);
    window->system = system;
    atomic_init(&window->size, width | (uint64_t)height << 32);
    return window;
}

uint32_t tezhip_layer_extent(const void *layer, uint32_t *width, uint32_t *height) {
    TezhipWindow *window = checked(layer);
    if (!window) return 0;
    if (window->system != SYSTEM_XCB) {
        uint64_t size = atomic_load(&window->size);
        *width = (uint32_t)size;
        *height = (uint32_t)(size >> 32);
        return 1;
    }
    /* The window may be another Tezhip library's, whose copy of this file loaded libxcb. */
    pthread_once(&xcb_once, load_xcb);
    if (!xcb_ready) return 0;
    void *error = NULL;
    Geometry *reply = xcb.geometry_reply(window->connection, xcb.get_geometry(window->connection, window->window), &error);
    free(error);
    if (!reply) return 0;
    *width = reply->width;
    *height = reply->height;
    free(reply);
    return 1;
}

uint32_t tezhip_layer_retain(const void *layer) {
    TezhipWindow *window = checked(layer);
    if (!window) return 0;
    atomic_fetch_add(&window->references, 1);
    return 1;
}

void tezhip_layer_release(const void *layer) {
    TezhipWindow *window = checked(layer);
    if (!window || atomic_fetch_sub(&window->references, 1) != 1) return;
    if (window->owned) {
        pthread_once(&xcb_once, load_xcb);
        if (xcb_ready) xcb.disconnect(window->connection);
    }
    munmap(window, sizeof *window);
}

/* A replacing swapchain's drawables: CAMetalLayer's alone. */
void tezhip_layer_keep_drawable(const void *layer, uint32_t width, uint32_t height) { (void)layer; (void)width; (void)height; }

EXPORT TezhipWindow *tezhip_window_xcb(void *connection, uint32_t id) {
    pthread_once(&xcb_once, load_xcb);
    if (!xcb_ready || !id) return NULL;
    int owned = !connection;
    if (owned) connection = xcb.connect(NULL, NULL);
    if (!connection) return NULL;
    TezhipWindow *window = xcb.has_error(connection) ? NULL : make(SYSTEM_XCB, 0, 0);
    if (!window) {
        if (owned) xcb.disconnect(connection);
        return NULL;
    }
    window->connection = connection;
    window->owned = owned;
    window->window = id;
    uint32_t width, height;
    if (!tezhip_layer_extent(window, &width, &height)) {
        tezhip_layer_release(window);
        return NULL;
    }
    return window;
}

EXPORT TezhipWindow *tezhip_window_wayland(void *display, void *surface, uint32_t width, uint32_t height) {
    if (!display || !surface || !width || !height) return NULL;
    TezhipWindow *window = make(SYSTEM_WAYLAND, width, height);
    if (window) {
        window->connection = display;
        window->surface = surface;
    }
    return window;
}

EXPORT TezhipWindow *tezhip_window_headless(uint32_t width, uint32_t height) {
    return width && height ? make(SYSTEM_HEADLESS, width, height) : NULL;
}

EXPORT void tezhip_window_resize(TezhipWindow *window, uint32_t width, uint32_t height) {
    if (checked(window) && window->system != SYSTEM_XCB) atomic_store(&window->size, width | (uint64_t)height << 32);
}
EXPORT void tezhip_window_release(TezhipWindow *window) { tezhip_layer_release(window); }

/* An EGL window: a TezhipWindow, or an X11 window's id, which is less than the address of one is (make). The windows open by
 * their ids are kept, so that a window asked for twice is the same one (eglCreateWindowSurface refuses a second surface). */
static pthread_mutex_t by_id_lock = PTHREAD_MUTEX_INITIALIZER;
static TezhipWindow *by_id;
void *tezhip_window_layer_open(const void *object, void **parent) {
    *parent = NULL;
    if ((uintptr_t)object > UINT32_MAX) return tezhip_layer_retain(object) ? (void *)object : NULL;
    uint32_t id = (uint32_t)(uintptr_t)object;
    pthread_mutex_lock(&by_id_lock);
    TezhipWindow *window = by_id;
    while (window && window->window != id) window = window->next;
    if (window) tezhip_layer_retain(window);
    else if ((window = tezhip_window_xcb(NULL, id))) {
        window->next = by_id;
        by_id = window;
    }
    pthread_mutex_unlock(&by_id_lock);
    return window;
}
void tezhip_window_layer_close(const void *layer, const void *parent) {
    (void)parent;
    TezhipWindow *window = checked(layer);
    if (!window) return;
    pthread_mutex_lock(&by_id_lock);
    if (atomic_load(&window->references) == 1) {
        TezhipWindow **at = &by_id;
        while (*at && *at != window) at = &(*at)->next;
        if (*at) *at = window->next;
    }
    tezhip_layer_release(window);
    pthread_mutex_unlock(&by_id_lock);
}
uint32_t tezhip_window_layer_follow(const void *layer, const void *parent, uint32_t *width, uint32_t *height) {
    (void)parent;
    return tezhip_layer_extent(layer, width, height);
}

/* The host's VkSurfaceKHR of a window, through its vkGetInstanceProcAddr. 0: refused; 1: made; 2: the window is headless, and has none. */
typedef void (*Function)(void);
/* What finishes its work before the process exits: a program may leave main, or call exit, without closing its devices, and the driver's
 * own exit handlers then take it down under a thread still in it. Those registered last run first: tezhip_host_exit_first puts these
 * before the ones registered so far. */
typedef struct Leaving { struct Leaving *next; int32_t (*finish)(void *); void *context; } Leaving;
static Leaving *leaving;
static pthread_mutex_t leaving_lock = PTHREAD_MUTEX_INITIALIZER;
static void leave(void) {
    pthread_mutex_lock(&leaving_lock);
    for (Leaving *l = leaving; l; l = l->next) l->finish(l->context);
    pthread_mutex_unlock(&leaving_lock);
}
void tezhip_host_exit_first(void) { atexit(leave); }
void tezhip_host_at_exit(int32_t (*finish)(void *), void *context) {
    Leaving *made = malloc(sizeof *made);
    if (!made) return;
    pthread_mutex_lock(&leaving_lock);
    *made = (Leaving){leaving, finish, context};
    leaving = made;
    pthread_mutex_unlock(&leaving_lock);
    tezhip_host_exit_first();
}
void tezhip_host_forget_exit(void *context) {
    pthread_mutex_lock(&leaving_lock);
    for (Leaving **at = &leaving; *at; at = &(*at)->next)
        if ((*at)->context == context) { Leaving *gone = *at; *at = gone->next; free(gone); break; }
    pthread_mutex_unlock(&leaving_lock);
}

/* The X connection a window is presented through, or NULL. A driver may leave a frame's requests in its buffer (NVIDIA's does on servers
 * it does not drive), where they would stay until something else is asked of the server: presents flush it. Any thread may. */
void *tezhip_host_connection(const void *layer) {
    TezhipWindow *window = checked(layer);
    if (!window || window->system != SYSTEM_XCB) return NULL;
    /* Another library may have opened the window (libtezhip_dxgi), with its own copy of these calls. */
    pthread_once(&xcb_once, load_xcb);
    return xcb_ready ? window->connection : NULL;
}
void tezhip_connection_flush(void *connection) { xcb.flush(connection); }

typedef struct { int32_t type; const void *next; uint32_t flags; void *connection; uint32_t window; } XcbInfo;
typedef struct { int32_t type; const void *next; uint32_t flags; void *display; void *surface; } WaylandInfo;
typedef int32_t (*Create)(void *instance, const void *info, const void *callbacks, void **surface);
uint32_t tezhip_host_surface(const void *layer, void *instance, Function (*lookup)(void *, const char *), void **surface) {
    TezhipWindow *window = checked(layer);
    *surface = NULL;
    if (!window) return 0;
    if (window->system == SYSTEM_HEADLESS) return 2;
    int x11 = window->system == SYSTEM_XCB;
    Create create = (Create)lookup(instance, x11 ? "vkCreateXcbSurfaceKHR" : "vkCreateWaylandSurfaceKHR");
    if (!create) return 0;
    XcbInfo xcb_info = {1000005000, NULL, 0, window->connection, window->window};             /* VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR */
    WaylandInfo wayland_info = {1000006000, NULL, 0, window->connection, window->surface};    /* ..._WAYLAND_SURFACE_CREATE_INFO_KHR */
    return create(instance, x11 ? (const void *)&xcb_info : &wayland_info, NULL, surface) == 0;
}

/* The Vulkan driver's window-system commands (src/vulkan/system.linux.yugo). Each makes a TezhipWindow of what the
 * program gives, and passes it to `make`, the driver's vkCreateMetalSurfaceEXT, which keeps it as it keeps a layer. */
typedef struct { int32_t type; const void *next; uint32_t flags; const void *layer; } LayerInfo;
typedef struct { int32_t type; const void *next; uint32_t flags; void *display; unsigned long window; } XlibInfo;
static Create make_surface;

static int32_t surface_of(TezhipWindow *window, void *instance, const void *callbacks, void **surface) {
    LayerInfo info = {1000217000, NULL, 0, window};          /* VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT */
    int32_t result = window ? make_surface(instance, &info, callbacks, surface) : -3;      /* VK_ERROR_INITIALIZATION_FAILED */
    tezhip_layer_release(window);
    return result;
}
static int32_t xcb_surface(void *instance, const XcbInfo *info, const void *callbacks, void **surface) {
    return surface_of(tezhip_window_xcb(info->connection, info->window), instance, callbacks, surface);
}
static int32_t xlib_surface(void *instance, const XlibInfo *info, const void *callbacks, void **surface) {
    void *library = dlopen("libX11-xcb.so.1", RTLD_NOW | RTLD_LOCAL);
    void *(*connection)(void *) = NULL;
    if (library) *(void **)&connection = dlsym(library, "XGetXCBConnection");
    return surface_of(connection ? tezhip_window_xcb(connection(info->display), (uint32_t)info->window) : NULL, instance, callbacks, surface);
}
/* A Wayland surface has the size of its swapchain: VkSurfaceCapabilitiesKHR's currentExtent is then 0xFFFFFFFF. */
static int32_t wayland_surface(void *instance, const WaylandInfo *info, const void *callbacks, void **surface) {
    return surface_of(tezhip_window_wayland(info->display, info->surface, UINT32_MAX, UINT32_MAX), instance, callbacks, surface);
}
/* Every queue presents to every display, as to every surface (surface_support). */
static uint32_t xcb_support(void *adapter, uint32_t family, void *connection, uint32_t visual) {
    (void)adapter; (void)connection; (void)visual;
    return family == 0;
}
static uint32_t xlib_support(void *adapter, uint32_t family, void *display, unsigned long visual) {
    (void)adapter; (void)display; (void)visual;
    return family == 0;
}
static uint32_t wayland_support(void *adapter, uint32_t family, void *display) {
    (void)adapter; (void)display;
    return family == 0;
}

Function tezhip_linux_surface_command(const uint8_t *text, Create make) {
    const char *name = (const char *)text;
    make_surface = make;
    if (!strcmp(name, "vkCreateXcbSurfaceKHR")) return (Function)xcb_surface;
    if (!strcmp(name, "vkCreateXlibSurfaceKHR")) return (Function)xlib_surface;
    if (!strcmp(name, "vkCreateWaylandSurfaceKHR")) return (Function)wayland_surface;
    if (!strcmp(name, "vkGetPhysicalDeviceXcbPresentationSupportKHR")) return (Function)xcb_support;
    if (!strcmp(name, "vkGetPhysicalDeviceXlibPresentationSupportKHR")) return (Function)xlib_support;
    if (!strcmp(name, "vkGetPhysicalDeviceWaylandPresentationSupportKHR")) return (Function)wayland_support;
    return NULL;
}

/* The calling thread's id and CPU time, and the process's id (src/d3d9/trace.yugo). */
uint32_t tezhip_trace_thread(uint64_t *host, int64_t *cpu_ns) {
    struct timespec time;
    *host = (uint64_t)gettid();
    *cpu_ns = clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) == 0 ? time.tv_sec * 1000000000ll + time.tv_nsec : -1;
    return (uint32_t)getpid();
}
