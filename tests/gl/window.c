// Tezhip's EGL window surfaces: window configs; surfaces on a CAMetalLayer,
// on an object whose -layer is one (as a layer-backed view), and on a plain CALayer, which gets a
// CAMetalLayer sublayer following its bounds and scale; eglSwapBuffers presenting the default
// framebuffer mirrored (GL's row 0 at the bottom of the drawable), read back from the drawable; swap
// behavior and interval (the least a config's, per target); resizing after a swap and when bound; one surface a window; a surface bound on one thread
// refused on another.
#define EGL_EGLEXT_PROTOTYPES 1
#ifdef __APPLE__
#include <dispatch/dispatch.h>
#else
#include <semaphore.h>
#include <stdlib.h>
typedef sem_t *dispatch_semaphore_t;
#define DISPATCH_TIME_FOREVER 0
static sem_t *dispatch_semaphore_create(int count) { sem_t *s = malloc(sizeof *s); sem_init(s, 0, (unsigned)count); return s; }
static void dispatch_semaphore_signal(sem_t *s) { sem_post(s); }
static void dispatch_semaphore_wait(sem_t *s, int forever) { (void)forever; while (sem_wait(s)) { } }
#endif
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

void *layer_metal(double width, double height);
void layer_resize(void *layer, double width, double height);
void layer_release(void *layer);
unsigned long layer_vended(void *layer);
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height);
void *layer_plain_sized(double width, double height, double scale);
void layer_plain_resize(void *layer, double width, double height);
int layer_sublayer_count(void *layer);
int layer_sublayer_state(void *layer, double *width, double *height, double *scale, double *drawable_width, double *drawable_height);
void *view_with_layer(void *layer);
void *not_a_layer(void);
void object_release(void *object);
#ifdef __linux__
uint32_t layer_window(void *layer);
#endif

static EGLDisplay display;
static EGLConfig config;
static const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};

// A presented texel (B, G, R bytes of a B8G8R8A8 drawable) as 0xRRGGBB.
static uint32_t shown(const uint8_t *drawable, uint32_t width, uint32_t x, uint32_t row) {
    const uint8_t *t = drawable + 4 * (row * width + x);
    return (uint32_t)t[2] << 16 | (uint32_t)t[1] << 8 | t[0];
}

// Clears all of the draw surface to `rgb`, then the GL rectangle (x, y, w, h) to `box`.
static void paint(uint32_t rgb, int x, int y, int w, int h, uint32_t box) {
    glClearColor((rgb >> 16 & 255) / 255.0f, (rgb >> 8 & 255) / 255.0f, (rgb & 255) / 255.0f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (w == 0) return;
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, w, h);
    glClearColor((box >> 16 & 255) / 255.0f, (box >> 8 & 255) / 255.0f, (box & 255) / 255.0f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}

// Swaps, waits for the present, and checks that `layer` showed `rgb` with the GL rectangle (x, y, w, h)
// in `box`: GL's row y is the drawable's row height - 1 - y.
static void expect_shown(void *layer, EGLSurface surface, uint32_t width, uint32_t height, uint32_t rgb, int x, int y, int w, int h, uint32_t box) {
    unsigned long before = layer_vended(layer);
    EXPECT(eglSwapBuffers(display, surface));
    glFinish();
    EXPECT(layer_vended(layer) == before + 1);
    static uint8_t drawable[4 * 64 * 64];
    EXPECT(layer_presented(layer, drawable, width, height) == 0);
    for (uint32_t row = 0; row < height; row++)
        for (uint32_t col = 0; col < width; col++) {
            int gl_y = (int)(height - 1 - row);
            int inside = (int)col >= x && (int)col < x + w && gl_y >= y && gl_y < y + h;
            EXPECT(shown(drawable, width, col, row) == (inside ? box : rgb));
        }
}

static EGLSurface bound;
static EGLContext other;
static dispatch_semaphore_t made, checked;

// Another thread with `bound` current through its own context, until the main thread has checked.
static void *hold_surface(void *unused) {
    (void)unused;
    EXPECT(eglMakeCurrent(display, bound, bound, other));
    dispatch_semaphore_signal(made);
    dispatch_semaphore_wait(checked, DISPATCH_TIME_FOREVER);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    return NULL;
}

int main(void) {
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));

    // The default display's configs make windows, whose swaps may preserve the color; the surfaceless
    // platform's make pbuffers alone.
    const EGLint windowed[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_SWAP_BEHAVIOR_PRESERVED_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 1, EGL_NONE};
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, windowed, &config, 1, &count) && count == 1);
    EGLint types = 0;
    EXPECT(eglGetConfigAttrib(display, config, EGL_SURFACE_TYPE, &types) && (types & EGL_WINDOW_BIT) && (types & EGL_PBUFFER_BIT));
    EGLDisplay surfaceless = eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
    EXPECT(eglInitialize(surfaceless, NULL, NULL));
    EGLConfig none;
    EXPECT(eglChooseConfig(surfaceless, windowed, &none, 1, &count) && count == 0);

    // A CAMetalLayer, presented into itself.
    void *layer = layer_metal(8, 4);
    EXPECT(eglCreateWindowSurface(surfaceless, config, (EGLNativeWindowType)layer, NULL) == EGL_NO_SURFACE && eglGetError() == EGL_BAD_MATCH);
    void *object = not_a_layer();
    EXPECT(eglCreateWindowSurface(display, config, (EGLNativeWindowType)object, NULL) == EGL_NO_SURFACE &&
        eglGetError() == EGL_BAD_NATIVE_WINDOW);
    object_release(object);
    const EGLint bogus[] = {EGL_WIDTH, 4, EGL_NONE};
    EXPECT(eglCreateWindowSurface(display, config, (EGLNativeWindowType)layer, bogus) == EGL_NO_SURFACE && eglGetError() == EGL_BAD_ATTRIBUTE);
    EGLSurface surface = eglCreateWindowSurface(display, config, (EGLNativeWindowType)layer, NULL);
    EXPECT(surface != EGL_NO_SURFACE);
    EXPECT(eglCreateWindowSurface(display, config, (EGLNativeWindowType)layer, NULL) == EGL_NO_SURFACE && eglGetError() == EGL_BAD_ALLOC);
    EGLint value = 0;
    EXPECT(eglQuerySurface(display, surface, EGL_WIDTH, &value) && value == 8);
    EXPECT(eglQuerySurface(display, surface, EGL_HEIGHT, &value) && value == 4);
    EXPECT(eglQuerySurface(display, surface, EGL_SWAP_BEHAVIOR, &value) && value == EGL_BUFFER_DESTROYED);
    // The pbuffer attributes of a window: no error, the value left as it was (EGL 1.4, 3.5.6).
    const EGLint pbuffer_only[] = {EGL_LARGEST_PBUFFER, EGL_TEXTURE_FORMAT, EGL_TEXTURE_TARGET, EGL_MIPMAP_TEXTURE, EGL_MIPMAP_LEVEL};
    for (int k = 0; k < 5; k++) {
        value = 77;
        EXPECT(eglQuerySurface(display, surface, pbuffer_only[k], &value) && value == 77);
    }
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(context != EGL_NO_CONTEXT);
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    GLint box[4];
    glGetIntegerv(GL_VIEWPORT, box);
    EXPECT(box[2] == 8 && box[3] == 4);

    // GL's bottom row is the drawable's last; glReadPixels counts rows as GL does.
    paint(0xff0000, 0, 0, 3, 1, 0x00ff00);
    uint32_t texel = 0;
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &texel);
    EXPECT(texel == 0xff00ff00);
    expect_shown(layer, surface, 8, 4, 0xff0000, 0, 0, 3, 1, 0x00ff00);
    paint(0x0000ff, 5, 2, 3, 2, 0xffff00);
    expect_shown(layer, surface, 8, 4, 0x0000ff, 5, 2, 3, 2, 0xffff00);

    // Preserved: a swap without drawing shows the same image again.
    EXPECT(eglSurfaceAttrib(display, surface, EGL_SWAP_BEHAVIOR, EGL_BUFFER_PRESERVED));
    EXPECT(eglQuerySurface(display, surface, EGL_SWAP_BEHAVIOR, &value) && value == EGL_BUFFER_PRESERVED);
    expect_shown(layer, surface, 8, 4, 0x0000ff, 5, 2, 3, 2, 0xffff00);
    EXPECT(eglSurfaceAttrib(display, surface, EGL_SWAP_BEHAVIOR, EGL_BUFFER_DESTROYED));

    // Without vertical sync (on Metal, the presenter made again), then with it. Host Vulkan's presenters are
    // FIFO alone on macOS: its configs' least interval is 1, which eglSwapInterval clamps to.
    const char *target = getenv("TEZHIP_GL_TARGET");
#ifdef __linux__
    const EGLint least = 0;
    (void)target;
#else
    const EGLint least = target != NULL && strcmp(target, "vulkan") == 0 ? 1 : 0;
#endif
    EXPECT(eglGetConfigAttrib(display, config, EGL_MIN_SWAP_INTERVAL, &value) && value == least);
    EXPECT(eglGetConfigAttrib(display, config, EGL_MAX_SWAP_INTERVAL, &value) && value == 1);
    EXPECT(eglSwapInterval(display, 0));
    paint(0x808080, 1, 1, 1, 1, 0x000000);
    expect_shown(layer, surface, 8, 4, 0x808080, 1, 1, 1, 1, 0x000000);
    EXPECT(eglSwapInterval(display, 1));

    // The layer resized: the surface takes the new size after the next swap; the viewport stays.
    layer_resize(layer, 5, 3);
    paint(0x00ffff, 0, 0, 0, 0, 0);
    EXPECT(eglSwapBuffers(display, surface));
    EXPECT(eglQuerySurface(display, surface, EGL_WIDTH, &value) && value == 5);
    EXPECT(eglQuerySurface(display, surface, EGL_HEIGHT, &value) && value == 3);
    glGetIntegerv(GL_VIEWPORT, box);
    EXPECT(box[2] == 8 && box[3] == 4);
    paint(0x0000ff, 0, 0, 1, 1, 0xffffff);
    expect_shown(layer, surface, 5, 3, 0x0000ff, 0, 0, 1, 1, 0xffffff);

    // A surface current on another thread cannot be bound here until that thread lets it go.
    bound = surface;
    other = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(other != EGL_NO_CONTEXT);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    made = dispatch_semaphore_create(0);
    checked = dispatch_semaphore_create(0);
    pthread_t thread;
    EXPECT(pthread_create(&thread, NULL, hold_surface, NULL) == 0);
    dispatch_semaphore_wait(made, DISPATCH_TIME_FOREVER);
    EXPECT(!eglMakeCurrent(display, surface, surface, context) && eglGetError() == EGL_BAD_ACCESS);
    dispatch_semaphore_signal(checked);
    EXPECT(pthread_join(thread, NULL) == 0);
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    EXPECT(eglDestroyContext(display, other));

#ifdef __linux__
    // An X11 window by its id, which has one surface.
    void *inner = layer_metal(4, 4);
    uint32_t id = layer_window(inner);
    EGLSurface viewed = eglCreateWindowSurface(display, config, (EGLNativeWindowType)(uintptr_t)id, NULL);
    EXPECT(viewed != EGL_NO_SURFACE);
    EXPECT(eglCreateWindowSurface(display, config, (EGLNativeWindowType)(uintptr_t)id, NULL) == EGL_NO_SURFACE && eglGetError() == EGL_BAD_ALLOC);
    EXPECT(eglMakeCurrent(display, viewed, viewed, context));
    paint(0x00ff00, 3, 3, 1, 1, 0xff00ff);
    expect_shown(inner, viewed, 4, 4, 0x00ff00, 3, 3, 1, 1, 0xff00ff);
#else
    // An object whose -layer is a CAMetalLayer (a layer-backed view): presented into that layer.
    void *inner = layer_metal(4, 4);
    void *view = view_with_layer(inner);
    EGLSurface viewed = eglCreateWindowSurface(display, config, (EGLNativeWindowType)view, NULL);
    EXPECT(viewed != EGL_NO_SURFACE);
    EXPECT(eglMakeCurrent(display, viewed, viewed, context));
    paint(0x00ff00, 3, 3, 1, 1, 0xff00ff);
    expect_shown(inner, viewed, 4, 4, 0x00ff00, 3, 3, 1, 1, 0xff00ff);

    // A plain CALayer (a view's ordinary backing layer) gets a CAMetalLayer sublayer at its bounds and
    // scale: the surface is 3 by 2 points at scale 2, 6 by 4 pixels.
    void *plain = layer_plain_sized(3, 2, 2);
    EGLSurface layered = eglCreateWindowSurface(display, config, (EGLNativeWindowType)plain, NULL);
    EXPECT(layered != EGL_NO_SURFACE);
    EXPECT(layer_sublayer_count(plain) == 1);
    EXPECT(eglCreateWindowSurface(display, config, (EGLNativeWindowType)plain, NULL) == EGL_NO_SURFACE && eglGetError() == EGL_BAD_ALLOC);
    EXPECT(layer_sublayer_count(plain) == 1);
    double w, h, scale, dw, dh;
    EXPECT(layer_sublayer_state(plain, &w, &h, &scale, &dw, &dh) == 0 && w == 3 && h == 2 && scale == 2);
    EXPECT(eglQuerySurface(display, layered, EGL_WIDTH, &value) && value == 6);
    EXPECT(eglQuerySurface(display, layered, EGL_HEIGHT, &value) && value == 4);
    EXPECT(eglMakeCurrent(display, layered, layered, context));
    paint(0xff0000, 0, 0, 0, 0, 0);
    EXPECT(eglSwapBuffers(display, layered));
    glFinish();
    EXPECT(layer_sublayer_state(plain, &w, &h, &scale, &dw, &dh) == 0 && dw == 6 && dh == 4);
    layer_plain_resize(plain, 4, 3);
    EXPECT(eglSwapBuffers(display, layered));
    EXPECT(layer_sublayer_state(plain, &w, &h, &scale, &dw, &dh) == 0 && w == 4 && h == 3);
    EXPECT(eglQuerySurface(display, layered, EGL_WIDTH, &value) && value == 8);
    EXPECT(eglQuerySurface(display, layered, EGL_HEIGHT, &value) && value == 6);
    paint(0x00ff00, 0, 0, 0, 0, 0);
    EXPECT(eglSwapBuffers(display, layered));
    glFinish();
    EXPECT(layer_sublayer_state(plain, &w, &h, &scale, &dw, &dh) == 0 && dw == 8 && dh == 6);

    // Destroyed while current, a surface goes once released; its sublayer leaves the layer then.
    EXPECT(eglDestroySurface(display, layered));
    EXPECT(layer_sublayer_count(plain) == 1);
#endif
    // Its layer resized while another surface was bound: bound again, it has the new size.
    layer_resize(layer, 7, 6);
    EXPECT(eglMakeCurrent(display, surface, surface, context));
#ifndef __linux__
    EXPECT(layer_sublayer_count(plain) == 0);
#endif
    EXPECT(eglQuerySurface(display, surface, EGL_WIDTH, &value) && value == 7);
    EXPECT(eglQuerySurface(display, surface, EGL_HEIGHT, &value) && value == 6);

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroySurface(display, viewed) && eglDestroySurface(display, surface) && eglDestroyContext(display, context));
    EXPECT(eglTerminate(display) && eglTerminate(surfaceless));
#ifndef __linux__
    object_release(view);
    object_release(plain);
#endif
    layer_release(inner);
    layer_release(layer);
    printf("gl window: ok\n");
    return 0;
}
