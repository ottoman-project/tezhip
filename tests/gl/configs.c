// Tezhip's RGB565, RGB888 and 4x multisampled configs: their bits; RGB565 colors
// widened as GL rounds; RGB888's alpha reading 1 for reads and blending; a multisampled pbuffer's sample counts,
// an edge resolved to partial coverage, sample coverage at 0.5 and alpha to coverage, a copy from it; and windows
// of the RGB565 and multisampled configs presented (the drawable read back).
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define W 4
#define H 4

void *layer_metal(double width, double height);
void layer_release(void *layer);
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height);

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }
static unsigned widen(unsigned v, unsigned bits) { unsigned most = (1u << bits) - 1; return (v * 255 + most / 2) / most; }

static EGLDisplay display;
static const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
static GLuint program;

static EGLConfig choose(EGLint red, EGLint green, EGLint blue, EGLint alpha, EGLint samples, EGLint surface) {
    const EGLint list[] = {EGL_SURFACE_TYPE, surface, EGL_RED_SIZE, red, EGL_GREEN_SIZE, green, EGL_BLUE_SIZE, blue, EGL_ALPHA_SIZE, alpha,
        EGL_SAMPLES, samples, EGL_NONE};
    EGLConfig configs[8];
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, list, configs, 8, &count) && count >= 1);
    // The first whose sizes are those asked (EGL's at-least matching lets larger ones through).
    for (int k = 0; k < count; k++) {
        EGLint r, g, b, a, s;
        eglGetConfigAttrib(display, configs[k], EGL_RED_SIZE, &r);
        eglGetConfigAttrib(display, configs[k], EGL_GREEN_SIZE, &g);
        eglGetConfigAttrib(display, configs[k], EGL_BLUE_SIZE, &b);
        eglGetConfigAttrib(display, configs[k], EGL_ALPHA_SIZE, &a);
        eglGetConfigAttrib(display, configs[k], EGL_SAMPLES, &s);
        if (r == red && g == green && b == blue && a == alpha && s == samples) return configs[k];
    }
    EXPECT(0);
    return NULL;
}

static void use_program(void) {
    if (program) { glUseProgram(program); return; }
    const char *vs_text = "attribute vec2 p;\nvoid main() { gl_Position = vec4(p, 0.0, 1.0); }\n";
    const char *fs_text = "precision mediump float;\nuniform vec4 color;\nvoid main() { gl_FragColor = color; }\n";
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &vs_text, NULL);
    glShaderSource(fs, 1, &fs_text, NULL);
    glCompileShader(vs);
    glCompileShader(fs);
    program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "p");
    glLinkProgram(program);
    glUseProgram(program);
}

// Draws the triangles `corners` (NDC pairs, `count` vertices) in `color` from client memory.
static void draw(const float *corners, int count, float r, float g, float b, float a) {
    glUseProgram(program);
    glUniform4f(glGetUniformLocation(program, "color"), r, g, b, a);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, corners);
    glEnableVertexAttribArray(0);
    glDrawArrays(GL_TRIANGLES, 0, count);
}

static const float whole[12] = {-1, -1, 1, -1, -1, 1, 1, -1, 1, 1, -1, 1};
// The lower-left half below the diagonal x + y = 0, which passes through the centers of pixels i + j = 3.
static const float lower_left[6] = {-1, -1, 1, -1, -1, 1};

static void read(uint32_t *out) {
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out);
    EXPECT(glGetError() == GL_NO_ERROR);
}

static EGLContext current(EGLConfig config, EGLSurface surface) {
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    program = 0;
    use_program();
    return context;
}

static void done(EGLContext context, EGLSurface surface) {
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, context) && eglDestroySurface(display, surface));
}

int main(void) {
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    uint32_t got[W * H];
    GLint v = 0;

    // RGB565: bits, a clear and a draw widened as GL rounds (0.6 of 63 is 38, read 154; 0.2 of 31 is 6, read 49).
    EGLConfig c565 = choose(5, 6, 5, 0, 0, EGL_PBUFFER_BIT);
    EGLSurface s = eglCreatePbufferSurface(display, c565, size);
    EGLContext ctx = current(c565, s);
    glGetIntegerv(GL_RED_BITS, &v);
    EXPECT(v == 5);
    glGetIntegerv(GL_GREEN_BITS, &v);
    EXPECT(v == 6);
    glGetIntegerv(GL_ALPHA_BITS, &v);
    EXPECT(v == 0);
    glClearColor(1, 0.6f, 0.2f, 0.3f);
    glClear(GL_COLOR_BUFFER_BIT);
    draw(lower_left, 3, 0, 0, 1, 1);
    read(got);
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) {
            if (i + j == 3) continue;                   // the edge's pixels: either
            uint32_t want = i + j < 3 ? rgba(0, 0, 255, 255) : rgba(255, widen(38, 6), widen(6, 5), 255);
            EXPECT(got[j * W + i] == want);
        }
    done(ctx, s);

    // RGB888: alpha reads 1, and blending's destination alpha is 1.
    EGLConfig c888 = choose(8, 8, 8, 0, 0, EGL_PBUFFER_BIT);
    s = eglCreatePbufferSurface(display, c888, size);
    ctx = current(c888, s);
    glGetIntegerv(GL_ALPHA_BITS, &v);
    EXPECT(v == 0);
    glClearColor(0.25f, 0.5f, 0.75f, 0.25f);
    glClear(GL_COLOR_BUFFER_BIT);
    read(got);
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(64, 128, 191, 255) || got[i] == rgba(64, 127, 191, 255));   // 0.5 is 127.5
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA);
    draw(whole, 6, 1, 0, 0, 0);
    glDisable(GL_BLEND);
    read(got);
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(255, 0, 0, 255));
    done(ctx, s);

    // 4x multisampled: the edge's pixels partly covered once resolved; coverage at 0.5 (2 of 4 samples); alpha to
    // coverage; a copy from it.
    EGLConfig cms = choose(8, 8, 8, 8, 4, EGL_PBUFFER_BIT);
    s = eglCreatePbufferSurface(display, cms, size);
    ctx = current(cms, s);
    glGetIntegerv(GL_SAMPLES, &v);
    EXPECT(v == 4);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &v);
    EXPECT(v == 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    draw(lower_left, 3, 1, 1, 1, 1);
    read(got);
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) {
            unsigned r = got[j * W + i] & 255;
            if (i + j < 3) EXPECT(r == 255);
            else if (i + j > 3) EXPECT(r == 0);
            else EXPECT(r > 0 && r < 255);
        }
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SAMPLE_COVERAGE);
    glSampleCoverage(0.5f, GL_FALSE);
    draw(whole, 6, 1, 1, 1, 1);
    glDisable(GL_SAMPLE_COVERAGE);
    read(got);
    for (int i = 0; i < W * H; i++) EXPECT((got[i] & 255) >= 126 && (got[i] & 255) <= 129);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    draw(whole, 6, 1, 1, 1, 0.5f);
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    read(got);
    unsigned total = 0;
    for (int i = 0; i < W * H; i++) total += got[i] & 255;
    EXPECT(total > 16 * 32 && total < 16 * 224);      // about half covered, however it dithers
    // A copy resolves first: the whole quad white, copied into a texture and read through a framebuffer.
    glClear(GL_COLOR_BUFFER_BIT);
    draw(whole, 6, 1, 1, 1, 1);
    GLuint texture, fb;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, W, H, 0);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    read(got);
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(255, 255, 255, 255));
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    done(ctx, s);

    // Windows: an RGB565 window presents its colors widened; a multisampled one presents its resolve.
    void *layer = layer_metal(W, H);
    EGLConfig w565 = choose(5, 6, 5, 0, 0, EGL_WINDOW_BIT);
    s = eglCreateWindowSurface(display, w565, (EGLNativeWindowType)layer, NULL);
    EXPECT(s != EGL_NO_SURFACE);
    ctx = current(w565, s);
    glClearColor(1, 0.6f, 0.2f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    EXPECT(eglSwapBuffers(display, s));
    glFinish();
    uint8_t drawable[W * H * 4];
    EXPECT(layer_presented(layer, drawable, W, H) == 0);
    for (int i = 0; i < W * H; i++) {
        EXPECT(drawable[4 * i + 2] == 255 && drawable[4 * i + 1] == widen(38, 6) && drawable[4 * i] == widen(6, 5));
    }
    done(ctx, s);
    EGLConfig wms = choose(8, 8, 8, 8, 4, EGL_WINDOW_BIT);
    s = eglCreateWindowSurface(display, wms, (EGLNativeWindowType)layer, NULL);
    EXPECT(s != EGL_NO_SURFACE);
    ctx = current(wms, s);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    draw(lower_left, 3, 1, 1, 1, 1);
    EXPECT(eglSwapBuffers(display, s));
    glFinish();
    EXPECT(layer_presented(layer, drawable, W, H) == 0);
    // The drawable's rows run top down: GL's row j is its row H - 1 - j.
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) {
            unsigned r = drawable[4 * ((H - 1 - j) * W + i) + 2];
            if (i + j < 3) EXPECT(r == 255);
            else if (i + j > 3) EXPECT(r == 0);
            else EXPECT(r > 0 && r < 255);
        }
    done(ctx, s);
    layer_release(layer);
    EXPECT(eglTerminate(display));
    printf("gl configs: ok\n");
    return 0;
}
