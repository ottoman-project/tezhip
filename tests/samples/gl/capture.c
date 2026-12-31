// Tezhip's GL sample gate (tests/samples/README.md, OpenGL ES): the libEGL.dylib the samples load (GLFW's
// _GLFW_EGL_LIBRARY, SDL's SDL_EGL_LIBRARY) in place of Tezhip's. Every EGL function is Tezhip's, re-exported,
// but eglSwapBuffers, which counts frames: at frame TEZHIP_SAMPLES_FRAMES it reads the back buffer into
// TEZHIP_SAMPLES_CAPTURE (a binary PPM, its top row first), presents it, and ends the process. Without
// TEZHIP_SAMPLES_CAPTURE (a run on screen) it only presents, and ends the process after TEZHIP_SAMPLES_FRAMES
// frames when that is set.
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>

typedef EGLBoolean (*SwapFunction)(EGLDisplay, EGLSurface);
typedef void (*ReadPixelsFunction)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
typedef void (*FinishFunction)(void);

static long frames;

static void capture(EGLDisplay display, EGLSurface surface, const char *path) {
    EGLint width = 0, height = 0;
    if (!eglQuerySurface(display, surface, EGL_WIDTH, &width) || !eglQuerySurface(display, surface, EGL_HEIGHT, &height) ||
        width <= 0 || height <= 0) {
        fprintf(stderr, "tezhip-samples: cannot read the surface's size\n");
        exit(3);
    }
    ReadPixelsFunction read_pixels = (ReadPixelsFunction)eglGetProcAddress("glReadPixels");
    FinishFunction finish = (FinishFunction)eglGetProcAddress("glFinish");
    uint8_t *pixels = malloc((size_t)width * (size_t)height * 4);
    if (!read_pixels || !finish || !pixels) {
        fprintf(stderr, "tezhip-samples: cannot read the frame\n");
        exit(3);
    }
    // (The program's own errors first: a frame it could not read is no picture.)
    GLenum (*get_error)(void) = (GLenum (*)(void))eglGetProcAddress("glGetError");
    for (GLenum e; (e = get_error());) fprintf(stderr, "tezhip-samples: the program left GL error 0x%x\n", e);
    // Rows one after another, whatever the program reads its own by (GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS and _PIXELS: ES 2.0 has none of
    // them, and answers with errors).
    void (*pixel_store)(GLenum, GLint) = (void (*)(GLenum, GLint))eglGetProcAddress("glPixelStorei");
    pixel_store(0x0D02, 0); pixel_store(0x0D03, 0); pixel_store(0x0D04, 0); pixel_store(GL_PACK_ALIGNMENT, 4);
    while (get_error()) {}
    finish();
    read_pixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    const GLenum error = get_error();
    if (error) {
        fprintf(stderr, "tezhip-samples: reading the frame gave GL error 0x%x\n", error);
        exit(3);
    }
    FILE *out = fopen(path, "wb");
    if (!out) {
        fprintf(stderr, "tezhip-samples: cannot write %s\n", path);
        exit(3);
    }
    fprintf(out, "P6\n%d %d\n255\n", width, height);
    // GL's rows count from the bottom; a PPM's from the top.
    for (EGLint y = height - 1; y >= 0; y--)
        for (EGLint x = 0; x < width; x++) fwrite(pixels + ((size_t)y * (size_t)width + (size_t)x) * 4, 1, 3, out);
    fclose(out);
    free(pixels);
    // A GLFW sample's own count (gl/glfw_sample.h), when it has one, beside the swaps counted here.
    const long *glfw_frames = (const long *)dlsym(RTLD_DEFAULT, "tezhip_samples_glfw_frames");
    fprintf(stderr, "tezhip-samples: captured frame %ld (%dx%d)%s%ld\n", frames, width, height, glfw_frames ? ", GLFW's count " : "",
            glfw_frames ? *glfw_frames : 0L);
}

EGLBoolean eglSwapBuffers(EGLDisplay display, EGLSurface surface) {
    static SwapFunction swap;
    if (!swap) swap = (SwapFunction)dlsym(RTLD_NEXT, "eglSwapBuffers");
    if (!swap) {
        fprintf(stderr, "tezhip-samples: Tezhip's eglSwapBuffers is missing\n");
        exit(3);
    }
    frames++;
    const char *wanted = getenv("TEZHIP_SAMPLES_FRAMES");
    const char *path = getenv("TEZHIP_SAMPLES_CAPTURE");
    long last = wanted ? strtol(wanted, NULL, 10) : 0;
    if (last > 0 && frames == last && path) capture(display, surface, path);
    EGLBoolean presented = swap(display, surface);
    if (!presented) fprintf(stderr, "tezhip-samples: eglSwapBuffers failed at frame %ld: 0x%x\n", frames, eglGetError());
    if (last > 0 && frames >= last) exit(presented ? 0 : 4);
    return presented;
}
