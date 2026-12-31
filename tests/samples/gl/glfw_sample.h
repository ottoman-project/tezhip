// Tezhip's GL sample gate (tests/samples/README.md, OpenGL ES): included before each GLFW sample's own source
// (-include), which stays as its authors wrote it.
//  - Windows ask for EGL contexts (GLFW_EGL_CONTEXT_API): GLFW's native contexts on macOS are Apple's GL, which
//    has no OpenGL ES. The sample's own hints (OpenGL ES 2.0) stay as it sets them.
//  - A capture run's windows are hidden (TEZHIP_SAMPLES_CAPTURE set); a run on screen shows them.
//  - glfwGetTime counts frames, 16 ms each from 1 s, so a capture does not depend on speed (as the Direct3D
//    samples' clocks do offscreen); glfwSwapBuffers counts them.
//  - Built with TEZHIP_SAMPLES_APPLE_GL (the LearnOpenGL samples' reference), windows keep GLFW's native contexts,
//    Apple's OpenGL, and glfwSwapBuffers captures frame TEZHIP_SAMPLES_FRAMES as gl/capture.c does Tezhip's.
//  - tests/wine/gl_samples.py builds Windows programs so too: their native contexts are WGL's.
//  - A sample that seeds from std::random_device (LearnOpenGL's 2.csm places its cubes so) gets the same numbers each run.
#ifndef TEZHIP_SAMPLES_GLFW_SAMPLE_H
#define TEZHIP_SAMPLES_GLFW_SAMPLE_H
#ifdef __cplusplus
#include <random>
#define random_device minstd_rand0
#endif
#include <stdlib.h>
#include <GLFW/glfw3.h>

#ifdef __cplusplus
extern "C" {
#endif
extern long tezhip_samples_glfw_frames;   // glfw_frames.c
#ifdef __cplusplus
}
#endif

#ifdef TEZHIP_SAMPLES_UNSCALED
// (tests/wine/gl_samples.py) The same random numbers in the Windows program and in the macOS one: Park and Miller's.
#ifdef __cplusplus
extern "C"
#else
extern
#endif
unsigned tezhip_samples_random_state;     // glfw_frames.c
static inline int tezhip_samples_random(void) {
    return (int)(tezhip_samples_random_state = (unsigned)((unsigned long long)tezhip_samples_random_state * 48271 % 0x7fffffff));
}
static inline void tezhip_samples_seed_random(unsigned seed) { tezhip_samples_random_state = seed % 0x7ffffffe + 1; }
#undef RAND_MAX
#define RAND_MAX 0x7fffffff
#define rand tezhip_samples_random
#define random tezhip_samples_random
#define srand tezhip_samples_seed_random
#define srandom tezhip_samples_seed_random
#define srand48 tezhip_samples_seed_random
#define drand48() (tezhip_samples_random() / 2147483648.0)
#endif

static inline GLFWwindow *tezhip_samples_create_window(int width, int height, const char *title, GLFWmonitor *monitor,
                                                       GLFWwindow *share) {
#ifndef TEZHIP_SAMPLES_APPLE_GL
    glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
#endif
#ifdef TEZHIP_SAMPLES_UNSCALED
    // As many pixels as Windows' windows have (tests/wine/gl_samples.py), whatever the display's scale. ImGui draws by points: its
    // window keeps its size, at a pixel a point (which GLFW does not always follow while a window is hidden).
    if (TEZHIP_SAMPLES_UNSCALED == 1) glfwWindowHint(GLFW_SCALE_FRAMEBUFFER, GLFW_FALSE);
    else if (TEZHIP_SAMPLES_UNSCALED == 2) {
        float across = 1, down = 1;
        glfwGetMonitorContentScale(glfwGetPrimaryMonitor(), &across, &down);
        width = (int)(width / across), height = (int)(height / down);
    }
#endif
    if (getenv("TEZHIP_SAMPLES_CAPTURE")) {
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
#ifdef _WIN32
        glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);     // Windows keeps a window with a title from being narrower than it
#endif
    }
    return glfwCreateWindow(width, height, title, monitor, share);
}

static inline double tezhip_samples_time(void) { return 1.0 + 0.016 * (double)tezhip_samples_glfw_frames; }

#ifdef TEZHIP_SAMPLES_APPLE_GL
#include <stdint.h>
#include <stdio.h>
// How OpenGL's functions are called: 32-bit Windows' take their arguments off the stack themselves.
#ifdef _WIN32
#define TEZHIP_SAMPLES_API __stdcall
#else
#define TEZHIP_SAMPLES_API
#endif
// Frame TEZHIP_SAMPLES_FRAMES's back buffer as a binary PPM, its top row first, at TEZHIP_SAMPLES_CAPTURE; then the
// process ends (as gl/capture.c's eglSwapBuffers).
static inline void tezhip_samples_apple_capture(GLFWwindow *window, long frame) {
    const char *wanted = getenv("TEZHIP_SAMPLES_FRAMES");
    const char *path = getenv("TEZHIP_SAMPLES_CAPTURE");
    long last = wanted ? strtol(wanted, NULL, 10) : 0;
    // GLFW swaps once while it makes a context (clearing it first), which gl/capture.c counts as frame 1 and this hook
    // does not see: the sample's frame `frame` is the swap `frame + 1`.
    if (last <= 0 || frame + 1 != last) return;
    if (path) {
        int width = 0, height = 0;
        glfwGetFramebufferSize(window, &width, &height);
        void (TEZHIP_SAMPLES_API *read_pixels)(int, int, int, int, unsigned, unsigned, void *) =
            (void (TEZHIP_SAMPLES_API *)(int, int, int, int, unsigned, unsigned, void *))glfwGetProcAddress("glReadPixels");
        void (TEZHIP_SAMPLES_API *finish)(void) = (void (TEZHIP_SAMPLES_API *)(void))glfwGetProcAddress("glFinish");
        uint8_t *pixels = (uint8_t *)malloc((size_t)width * (size_t)height * 4);
        FILE *out = fopen(path, "wb");
        if (!read_pixels || !finish || !pixels || !out || width <= 0 || height <= 0) exit(3);
        finish();
        // Rows one after another, whatever the program reads its own by (gl/capture.c).
        void (TEZHIP_SAMPLES_API *pixel_store)(unsigned, int) = (void (TEZHIP_SAMPLES_API *)(unsigned, int))glfwGetProcAddress("glPixelStorei");
        pixel_store(0x0D02, 0); pixel_store(0x0D03, 0); pixel_store(0x0D04, 0); pixel_store(0x0D05, 4);
        read_pixels(0, 0, width, height, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, pixels);
        fprintf(out, "P6\n%d %d\n255\n", width, height);
        for (int y = height - 1; y >= 0; y--)
            for (int x = 0; x < width; x++) fwrite(pixels + ((size_t)y * (size_t)width + (size_t)x) * 4, 1, 3, out);
        fclose(out);
        free(pixels);
    }
    exit(0);
}
#endif

static inline void tezhip_samples_swap(GLFWwindow *window) {
    tezhip_samples_glfw_frames++;
#ifdef TEZHIP_SAMPLES_APPLE_GL
    tezhip_samples_apple_capture(window, tezhip_samples_glfw_frames);
#endif
    glfwSwapBuffers(window);
}

#define glfwCreateWindow tezhip_samples_create_window
#define glfwGetTime tezhip_samples_time
#define glfwSwapBuffers tezhip_samples_swap
#endif
