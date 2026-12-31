// Tezhip's EGL and first GL ES 2.0 drawing: displays, configs, pbuffers,
// contexts and eglMakeCurrent; glClear (whole surfaces as passes that clear, scissored ones inside
// passes) read back with glReadPixels, rows as GL numbers them (row 0 at the bottom); GL's errors;
// two contexts on one display; the surfaceless platform; eglTerminate and initializing again.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EGL_EGLEXT_PROTOTYPES 1
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define W 8
#define H 6

static uint32_t pixels[W * H];

static int read_all(void) {
    memset(pixels, 0xcc, sizeof pixels);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    return glGetError() == GL_NO_ERROR;
}

// RGBA bytes as a little-endian word: red in the low byte.
static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(display != EGL_NO_DISPLAY);
    EXPECT(eglQueryString(display, EGL_VENDOR) == NULL && eglGetError() == EGL_NOT_INITIALIZED);
    EGLint major = 0, minor = 0;
    EXPECT(eglInitialize(display, &major, &minor) && major == 1 && minor == 4);
    EXPECT(strcmp(eglQueryString(display, EGL_VENDOR), "Tezhip") == 0);
    EXPECT(strstr(eglQueryString(display, EGL_EXTENSIONS), "EGL_KHR_surfaceless_context") != NULL);
    // Metal offers desktop OpenGL too, host Vulkan ES 2.0 alone (tests/gl/versions.c).
    const char *named = getenv("TEZHIP_GL_TARGET");
    const int vulkan = named && strcmp(named, "vulkan") == 0;
    EXPECT(strcmp(eglQueryString(display, EGL_CLIENT_APIS), vulkan ? "OpenGL_ES" : "OpenGL OpenGL_ES") == 0);

    // Configs: RGBA8, RGB888 and RGB565, with depth and stencil and without, and RGBA8 at 4 samples. EGL's sort
    // puts the smaller buffer first, then the smaller depth: asking for nothing gets RGB565 without depth first;
    // asking for 8-bit colors and depth gets the single-sampled RGBA8 config before the multisampled one.
    EGLint count = 0;
    EXPECT(eglGetConfigs(display, NULL, 0, &count) && count == 7);
    const EGLint any[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
    EGLConfig configs[4];
    EXPECT(eglChooseConfig(display, any, configs, 4, &count) && count == 4);
    EGLint depth = -1;
    EXPECT(eglGetConfigAttrib(display, configs[0], EGL_DEPTH_SIZE, &depth) && depth == 0);
    EGLint buffer_bits = -1;
    EXPECT(eglGetConfigAttrib(display, configs[0], EGL_BUFFER_SIZE, &buffer_bits) && buffer_bits == 16);
    const EGLint deep[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 16, EGL_STENCIL_SIZE, 8, EGL_NONE};
    EXPECT(eglChooseConfig(display, deep, configs, 4, &count) && count == 2);
    EXPECT(eglGetConfigAttrib(display, configs[0], EGL_DEPTH_SIZE, &depth) && depth == 24);
    EGLint samples = -1;
    EXPECT(eglGetConfigAttrib(display, configs[0], EGL_SAMPLES, &samples) && samples == 0);
    EXPECT(eglGetConfigAttrib(display, configs[1], EGL_SAMPLES, &samples) && samples == 4);
    const EGLint pixmaps[] = {EGL_SURFACE_TYPE, EGL_PIXMAP_BIT, EGL_NONE};
    EXPECT(eglChooseConfig(display, pixmaps, configs, 4, &count) && count == 0);
    const EGLint bogus[] = {0x7777, 1, EGL_NONE};
    EXPECT(!eglChooseConfig(display, bogus, configs, 4, &count) && eglGetError() == EGL_BAD_ATTRIBUTE);
    // Values an enumerated or boolean attribute does not take (dEQP-EGL's negative_api.choose_config).
    const EGLint transparent[] = {EGL_TRANSPARENT_TYPE, 6, EGL_NONE};
    EXPECT(!eglChooseConfig(display, transparent, configs, 4, &count) && eglGetError() == EGL_BAD_ATTRIBUTE);
    const EGLint buffer_type[] = {EGL_COLOR_BUFFER_TYPE, 0, EGL_NONE};
    EXPECT(!eglChooseConfig(display, buffer_type, configs, 4, &count) && eglGetError() == EGL_BAD_ATTRIBUTE);
    const EGLint native[] = {EGL_NATIVE_RENDERABLE, 6, EGL_NONE};
    EXPECT(!eglChooseConfig(display, native, configs, 4, &count) && eglGetError() == EGL_BAD_ATTRIBUTE);
    // A repeated attribute takes its last value: no config has an alpha mask, so 1 then 0 chooses all seven.
    const EGLint repeated[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_ALPHA_MASK_SIZE, 1, EGL_ALPHA_MASK_SIZE, 0, EGL_NONE};
    EXPECT(eglChooseConfig(display, repeated, NULL, 0, &count) && count == 7);
    const EGLint masked[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_ALPHA_MASK_SIZE, 0, EGL_ALPHA_MASK_SIZE, 1, EGL_NONE};
    EXPECT(eglChooseConfig(display, masked, NULL, 0, &count) && count == 0);
    EGLConfig config;
    EXPECT(eglChooseConfig(display, deep, &config, 1, &count) && count == 1);

    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);
    EGLint value = 0;
    EXPECT(eglQuerySurface(display, surface, EGL_WIDTH, &value) && value == W);
    EXPECT(eglQuerySurface(display, surface, EGL_HEIGHT, &value) && value == H);
    // OpenGL ES 1 and 3: no config renders them (EGL_BAD_CONFIG); version 4 does not exist.
    const EGLint es1[] = {EGL_CONTEXT_CLIENT_VERSION, 1, EGL_NONE};
    EXPECT(eglCreateContext(display, config, EGL_NO_CONTEXT, es1) == EGL_NO_CONTEXT && eglGetError() == EGL_BAD_CONFIG);
    EXPECT(eglCreateContext(display, config, EGL_NO_CONTEXT, NULL) == EGL_NO_CONTEXT && eglGetError() == EGL_BAD_CONFIG);
    const EGLint es3[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    if (vulkan) EXPECT(eglCreateContext(display, config, EGL_NO_CONTEXT, es3) == EGL_NO_CONTEXT && eglGetError() == EGL_BAD_CONFIG);
    const EGLint es4[] = {EGL_CONTEXT_CLIENT_VERSION, 4, EGL_NONE};
    EXPECT(eglCreateContext(display, config, EGL_NO_CONTEXT, es4) == EGL_NO_CONTEXT && eglGetError() == EGL_BAD_MATCH);
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(context != EGL_NO_CONTEXT);
    EXPECT(!eglMakeCurrent(display, surface, EGL_NO_SURFACE, context) && eglGetError() == EGL_BAD_MATCH);
    EXPECT(!eglMakeCurrent(display, (EGLSurface)(uintptr_t)0x1234, (EGLSurface)(uintptr_t)0x1234, context) && eglGetError() == EGL_BAD_SURFACE);
    // Handles of all ones, as dEQP-EGL's negative_api cases pass: errors, not traps.
    EGLSurface ones = (EGLSurface)(intptr_t)-1;
    EXPECT(!eglMakeCurrent(display, ones, ones, context) && eglGetError() == EGL_BAD_SURFACE);
    EXPECT(!eglMakeCurrent(display, surface, surface, (EGLContext)(intptr_t)-1) && eglGetError() == EGL_BAD_CONTEXT);
    EXPECT(!eglDestroySurface(display, ones) && eglGetError() == EGL_BAD_SURFACE);
    EXPECT(!eglDestroyContext(display, (EGLContext)(intptr_t)-1) && eglGetError() == EGL_BAD_CONTEXT);
    EXPECT(!eglQuerySurface(display, ones, EGL_WIDTH, &value) && eglGetError() == EGL_BAD_SURFACE);
    EXPECT(!eglSwapBuffers(display, ones) && eglGetError() == EGL_BAD_SURFACE);
    // EGL 1.4 releases through a display only; the resolve filter is the default (no config has the box bit).
    EXPECT(!eglMakeCurrent(EGL_NO_DISPLAY, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) && eglGetError() == EGL_BAD_DISPLAY);
    EXPECT(eglSurfaceAttrib(display, surface, EGL_MULTISAMPLE_RESOLVE, EGL_MULTISAMPLE_RESOLVE_DEFAULT));
    EXPECT(!eglSurfaceAttrib(display, surface, EGL_MULTISAMPLE_RESOLVE, EGL_MULTISAMPLE_RESOLVE_BOX) && eglGetError() == EGL_BAD_MATCH);
    EXPECT(!eglSurfaceAttrib(display, surface, EGL_MULTISAMPLE_RESOLVE, 0x1234) && eglGetError() == EGL_BAD_PARAMETER);
    // A pbuffer's EGL_LARGEST_PBUFFER is read (0: not asked for).
    value = 77;
    EXPECT(eglQuerySurface(display, surface, EGL_LARGEST_PBUFFER, &value) && value == 0);
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    EXPECT(eglGetCurrentContext() == context && eglGetCurrentSurface(EGL_DRAW) == surface && eglGetCurrentDisplay() == display);

    EXPECT(strcmp((const char *)glGetString(GL_VERSION), "OpenGL ES 2.0 Tezhip") == 0);
    const char *target = getenv("TEZHIP_GL_TARGET");
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    EXPECT(strstr(renderer, target && strcmp(target, "vulkan") == 0 ? "Vulkan" : "Metal") != NULL);
    // The first draw surface sets the viewport and scissor box.
    GLint box[4] = {0};
    glGetIntegerv(GL_VIEWPORT, box);
    EXPECT(box[0] == 0 && box[1] == 0 && box[2] == W && box[3] == H);
    glGetIntegerv(GL_SCISSOR_BOX, box);
    EXPECT(box[2] == W && box[3] == H);
    GLint bits = 0;
    glGetIntegerv(GL_DEPTH_BITS, &bits);
    EXPECT(bits == 24);
    EXPECT(glIsEnabled(GL_DITHER) && !glIsEnabled(GL_SCISSOR_TEST));

    // A whole clear.
    glClearColor(1, 0, 0, 1);
    glClearDepthf(0.5f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    EXPECT(read_all());
    for (int i = 0; i < W * H; i++) EXPECT(pixels[i] == rgba(255, 0, 0, 255));

    // A scissored clear: the box (2, 1)-(5, 3), rows counted from the bottom.
    glEnable(GL_SCISSOR_TEST);
    glScissor(2, 1, 3, 2);
    glClearColor(0, 1, 0, 0.502f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    EXPECT(read_all());
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int inside = x >= 2 && x < 5 && y >= 1 && y < 3;
            EXPECT(pixels[y * W + x] == (inside ? rgba(0, 255, 0, 128) : rgba(255, 0, 0, 255)));
        }

    // A part read at an alignment of 8: rows of 3 pixels, 16 bytes apart; outside the surface untouched.
    uint8_t part[4 * 16];
    memset(part, 0xaa, sizeof part);
    glPixelStorei(GL_PACK_ALIGNMENT, 8);
    glReadPixels(6, 1, 3, 2, GL_RGBA, GL_UNSIGNED_BYTE, part);
    EXPECT(glGetError() == GL_NO_ERROR);
    uint32_t first;
    memcpy(&first, part, 4);
    EXPECT(first == rgba(255, 0, 0, 255));
    EXPECT(part[8] == 0xaa && part[12] == 0xaa);        // x 8: past the surface
    memcpy(&first, part + 16, 4);
    EXPECT(first == rgba(255, 0, 0, 255));
    glPixelStorei(GL_PACK_ALIGNMENT, 4);

    // Channels held back by the color mask are not cleared yet (a partly masked clear needs a draw);
    // a fully masked one clears nothing.
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    EXPECT(read_all());
    EXPECT(pixels[0] == rgba(255, 0, 0, 255));

    glClear(0x1);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glReadPixels(0, 0, 1, 1, GL_RGB, GL_UNSIGNED_BYTE, pixels);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glReadPixels(0, 0, 1, 1, 0x1234, GL_UNSIGNED_BYTE, pixels);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glViewport(0, 0, -1, 1);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glEnable(0x1234);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glPixelStorei(GL_PACK_ALIGNMENT, 3);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    EXPECT(glGetError() == GL_NO_ERROR);
    GLfloat color[4];
    glGetFloatv(GL_COLOR_CLEAR_VALUE, color);
    EXPECT(color[2] == 1 && color[3] == 1);
    glClearColor(2, -1, 0.25f, 1);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, color);
    EXPECT(color[0] == 1 && color[1] == 0 && color[2] == 0.25f);

    // A second context on a second pbuffer: both go to the display's one queue.
    EGLConfig plain;
    const EGLint shallow[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EXPECT(eglChooseConfig(display, shallow, &plain, 1, &count) && count == 1);
    EGLSurface second_surface = eglCreatePbufferSurface(display, plain, size);
    EGLContext second = eglCreateContext(display, plain, EGL_NO_CONTEXT, es2);
    EXPECT(second_surface != EGL_NO_SURFACE && second != EGL_NO_CONTEXT);
    EXPECT(eglMakeCurrent(display, second_surface, second_surface, second));
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    EXPECT(read_all());
    EXPECT(pixels[0] == rgba(0, 0, 255, 255));
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    EXPECT(read_all());
    EXPECT(pixels[0] == rgba(255, 0, 0, 255) && pixels[1 * W + 2] == rgba(0, 255, 0, 128));
    EXPECT(eglDestroyContext(display, second) && eglDestroySurface(display, second_surface));
    EXPECT(!eglDestroyContext(display, second) && eglGetError() == EGL_BAD_CONTEXT);

    // Terminated while current: the context and its surface stay usable until released, and
    // initializing again keeps the device they use.
    EXPECT(eglTerminate(display));
    EXPECT(eglGetCurrentContext() == EGL_NO_CONTEXT);        // no longer named by the display
    glClearColor(1, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    EXPECT(read_all() && pixels[0] == rgba(255, 255, 0, 255));
    EXPECT(eglInitialize(display, NULL, NULL));
    EXPECT(eglQuerySurface(display, surface, EGL_WIDTH, &value) == EGL_FALSE && eglGetError() == EGL_BAD_SURFACE);
    glClearColor(0, 1, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    EXPECT(read_all() && pixels[0] == rgba(0, 255, 255, 255));
    surface = eglCreatePbufferSurface(display, config, size);
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT);
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    glClearColor(1, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    EXPECT(read_all() && pixels[0] == rgba(255, 0, 255, 255));

    // Releasing, destroying and terminating.
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglGetCurrentContext() == EGL_NO_CONTEXT);
    EXPECT(eglDestroySurface(display, surface) && eglDestroyContext(display, context));
    EXPECT(eglTerminate(display));
    EXPECT(eglInitialize(display, NULL, NULL));

    // The surfaceless platform: a context current without surfaces has no default framebuffer.
    EGLDisplay surfaceless = eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
    EXPECT(surfaceless != EGL_NO_DISPLAY && surfaceless != display);
    EXPECT(eglInitialize(surfaceless, NULL, NULL));
    EGLContext bare = eglCreateContext(surfaceless, NULL, EGL_NO_CONTEXT, es2);
    EXPECT(bare != EGL_NO_CONTEXT);
    EXPECT(eglMakeCurrent(surfaceless, EGL_NO_SURFACE, EGL_NO_SURFACE, bare));
    glClear(GL_COLOR_BUFFER_BIT);
    EXPECT(glGetError() == GL_INVALID_FRAMEBUFFER_OPERATION);
    EXPECT(eglMakeCurrent(surfaceless, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(surfaceless, bare));
    EXPECT(eglTerminate(surfaceless) && eglTerminate(display));
    printf("gl clear: ok\n");
    return 0;
}
