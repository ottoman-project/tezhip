// Tezhip's GL ES 2.0 objects: names; buffers and their state;
// renderbuffers of every renderbuffer format; framebuffer objects, their completeness, clears and reads
// (every pixel checked, 16-bit colors widened by GL's rounding, formats without alpha reading 1); the
// default framebuffer untouched by them; renderbuffers respecified under a framebuffer; share groups.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

// An n-bit channel's 8-bit value as GL reads it: round(round(f * (2^n - 1)) * 255 / (2^n - 1)).
static unsigned channel(float f, unsigned bits) {
    unsigned most = (1u << bits) - 1;
    unsigned v = (unsigned)(f * most + 0.5f);
    return (v * 255 + most / 2) / most;
}

// Every pixel of the w by h read framebuffer is `color`, but GL's rectangle (x, y, bw, bh) is `box`.
#define expect_pixels(...) expect_pixels_at(__LINE__, __VA_ARGS__)
static void expect_pixels_at(int line, int w, int h, uint32_t color, int x, int y, int bw, int bh, uint32_t box) {
    static uint32_t pixels[64 * 64];
    memset(pixels, 0xcd, sizeof pixels);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, error); exit(1); }
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int inside = i >= x && i < x + bw && j >= y && j < y + bh;
            if (pixels[j * w + i] != (inside ? box : color)) {
                fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i, j, pixels[j * w + i], inside ? box : color);
                exit(1);
            }
        }
}

static GLuint renderbuffer(GLenum format, int w, int h) {
    GLuint name = 0;
    glGenRenderbuffers(1, &name);
    glBindRenderbuffer(GL_RENDERBUFFER, name);
    glRenderbufferStorage(GL_RENDERBUFFER, format, w, h);
    EXPECT(glGetError() == GL_NO_ERROR);
    return name;
}

static void clear_color(float r, float g, float b, float a) {
    glClearColor(r, g, b, a);
    glClear(GL_COLOR_BUFFER_BIT);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint deep[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 1, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, deep, &config, 1, &count) && count == 1);
    const EGLint size[] = {EGL_WIDTH, 8, EGL_HEIGHT, 6, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
    EXPECT(strstr(extensions, "GL_OES_rgb8_rgba8") && strstr(extensions, "GL_OES_packed_depth_stencil") && strstr(extensions, "GL_OES_depth24"));
    clear_color(0, 0, 1, 1);

    // Buffers: names, binding, state and errors.
    GLuint buffers[2] = {0, 0};
    glGenBuffers(2, buffers);
    EXPECT(buffers[0] != 0 && buffers[1] != 0 && buffers[0] != buffers[1]);
    EXPECT(!glIsBuffer(buffers[0]));                 // reserved, not yet a buffer
    glBufferData(GL_ARRAY_BUFFER, 4, NULL, GL_STATIC_DRAW);
    EXPECT(glGetError() == GL_INVALID_OPERATION);    // none bound
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    EXPECT(glIsBuffer(buffers[0]));
    glBindBuffer(0x1234, buffers[0]);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    const uint8_t bytes[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    glBufferData(GL_ARRAY_BUFFER, 16, bytes, GL_DYNAMIC_DRAW);
    GLint value = 0;
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &value);
    EXPECT(value == 16);
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_USAGE, &value);
    EXPECT(value == GL_DYNAMIC_DRAW);
    glBufferSubData(GL_ARRAY_BUFFER, 12, 4, bytes);
    EXPECT(glGetError() == GL_NO_ERROR);
    glBufferSubData(GL_ARRAY_BUFFER, 13, 4, bytes);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glBufferData(GL_ARRAY_BUFFER, -1, NULL, GL_STATIC_DRAW);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glBufferData(GL_ARRAY_BUFFER, 4, NULL, 0x1234);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 77);       // a name never generated makes a buffer too
    EXPECT(glIsBuffer(77));
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &value);
    EXPECT(value == (GLint)buffers[0]);
    glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &value);
    EXPECT(value == 77);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, 0, NULL, GL_STATIC_DRAW);
    glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_SIZE, &value);
    EXPECT(value == 0);
    glDeleteBuffers(2, buffers);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &value);
    EXPECT(value == 0 && !glIsBuffer(buffers[0]));
    GLuint again = 0;
    glGenBuffers(1, &again);
    EXPECT(again == buffers[0]);                    // a deleted name is handed out again
    GLuint seventy_seven = 77;
    glDeleteBuffers(1, &seventy_seven);
    glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &value);
    EXPECT(value == 0);

    // A framebuffer of RGBA8 color and packed depth-stencil, 5 by 4.
    GLuint color = renderbuffer(GL_RGBA8_OES, 5, 4);
    GLuint depth_stencil = renderbuffer(GL_DEPTH24_STENCIL8_OES, 5, 4);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_DEPTH_SIZE, &value);
    EXPECT(value == 24);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &value);
    EXPECT(value == 5);
    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    EXPECT(!glIsFramebuffer(fb));
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    EXPECT(glIsFramebuffer(fb));
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
    glClear(GL_COLOR_BUFFER_BIT);
    EXPECT(glGetError() == GL_INVALID_FRAMEBUFFER_OPERATION);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_stencil);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth_stencil);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &value);
    EXPECT(value == GL_RENDERBUFFER);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &value);
    EXPECT(value == (GLint)color);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &value);
    EXPECT(value == (GLint)fb);
    glGetIntegerv(GL_DEPTH_BITS, &value);
    EXPECT(value == 24);
    glGetIntegerv(GL_STENCIL_BITS, &value);
    EXPECT(value == 8);
    glClearColor(1, 0, 0, 1);
    glClearDepthf(0.25f);
    glClearStencil(3);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(1, 2, 3, 1);
    clear_color(0, 1, 0, 0.502f);
    glDisable(GL_SCISSOR_TEST);
    expect_pixels(5, 4, rgba(255, 0, 0, 255), 1, 2, 3, 1, rgba(0, 255, 0, 128));
    // The default framebuffer kept its own pixels.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glGetIntegerv(GL_DEPTH_BITS, &value);
    EXPECT(value == 24);
    expect_pixels(8, 6, rgba(0, 0, 255, 255), 0, 0, 0, 0, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    expect_pixels(5, 4, rgba(255, 0, 0, 255), 1, 2, 3, 1, rgba(0, 255, 0, 128));

    // Respecified under the bound framebuffer (with a pass on it recorded): the next clear takes the new
    // size, and the stencil image too must match it.
    clear_color(1, 1, 0, 1);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8_OES, 3, 2);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_stencil);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES, 3, 2);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    clear_color(0, 1, 1, 1);
    expect_pixels(3, 2, rgba(0, 255, 255, 255), 0, 0, 0, 0, 0);

    // Completeness: a depth format at the color point, a zero-sized image, separate depth and stencil
    // images (one depth-stencil image a pass).
    GLuint depth16 = renderbuffer(GL_DEPTH_COMPONENT16, 3, 2);
    GLuint stencil8 = renderbuffer(GL_STENCIL_INDEX8, 3, 2);
    GLuint empty = renderbuffer(GL_RGBA4, 0, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, depth16);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, empty);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth16);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, stencil8);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_UNSUPPORTED);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glGetIntegerv(GL_DEPTH_BITS, &value);
    EXPECT(value == 0);
    glGetIntegerv(GL_STENCIL_BITS, &value);
    EXPECT(value == 8);
    glClear(GL_STENCIL_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    EXPECT(glGetError() == GL_NO_ERROR);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth16);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClear(GL_DEPTH_BUFFER_BIT);
    EXPECT(glGetError() == GL_NO_ERROR);
    uint32_t texel = 0;
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &texel);
    EXPECT(glGetError() == GL_INVALID_OPERATION);   // no color to read
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, 99);
    EXPECT(glGetError() == GL_INVALID_OPERATION);   // no renderbuffer of that name

    // Each 16-bit color format, read back widened as GL rounds; formats without alpha read 1. A device may store more
    // bits than asked for (NVIDIA renders to no RGBA4), which it then reports and keeps.
    struct { GLenum format; unsigned bits[4]; } packed[] = {
        {GL_RGB565, {5, 6, 5, 0}}, {GL_RGBA4, {4, 4, 4, 4}}, {GL_RGB5_A1, {5, 5, 5, 1}}, {GL_RGB8_OES, {8, 8, 8, 0}},
    };
    const float c[4] = {0.2f, 0.6f, 1.0f, 0.75f};
    for (unsigned k = 0; k < sizeof packed / sizeof packed[0]; k++) {
        GLuint rb = renderbuffer(packed[k].format, 4, 3);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
        EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        glGetIntegerv(GL_ALPHA_BITS, &value);
        EXPECT(packed[k].bits[3] ? value >= (GLint)packed[k].bits[3] : value == 0);
        const GLenum stored[4] = {GL_RED_BITS, GL_GREEN_BITS, GL_BLUE_BITS, GL_ALPHA_BITS};
        for (int n = 0; n < 4; n++) {
            glGetIntegerv(stored[n], &value);
            EXPECT(value >= (GLint)packed[k].bits[n] && value <= 8);
            packed[k].bits[n] = (unsigned)value;
        }
        // A new RGB8 image already reads alpha 1.
        if (packed[k].format == GL_RGB8_OES) expect_pixels(4, 3, rgba(0, 0, 0, 255), 0, 0, 0, 0, 0);
        clear_color(c[0], c[1], c[2], c[3]);
        unsigned a = packed[k].bits[3] ? channel(c[3], packed[k].bits[3]) : 255;
        expect_pixels(4, 3, rgba(channel(c[0], packed[k].bits[0]), channel(c[1], packed[k].bits[1]), channel(c[2], packed[k].bits[2]), a), 0, 0, 0, 0, 0);
        glDeleteRenderbuffers(1, &rb);
        // Deleted while attached to the bound framebuffer: detached.
        EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
    }

    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA, 1, 1);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA4, -1, 1);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &value);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA4, value + 1, 1);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glBindFramebuffer(GL_RENDERBUFFER, fb);
    EXPECT(glGetError() == GL_INVALID_ENUM);

    // Deleted while attached to a framebuffer that is not bound: still attached (GL ES 2.0, 4.4.5), the
    // attachment naming it, though the name is free.
    GLuint other_fb = 0, other_rb = 0, other_texture = 0;
    glGenFramebuffers(1, &other_fb);
    glGenRenderbuffers(1, &other_rb);
    glGenTextures(1, &other_texture);
    glBindFramebuffer(GL_FRAMEBUFFER, other_fb);
    glBindRenderbuffer(GL_RENDERBUFFER, other_rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, 4, 4);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, other_rb);
    glBindTexture(GL_TEXTURE_2D, other_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, other_texture, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glDeleteRenderbuffers(1, &other_rb);
    glDeleteTextures(1, &other_texture);
    EXPECT(!glIsRenderbuffer(other_rb) && !glIsTexture(other_texture));
    glBindFramebuffer(GL_FRAMEBUFFER, other_fb);
    GLint attached = 0;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &attached);
    EXPECT(attached == GL_TEXTURE);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &attached);
    EXPECT(attached == (GLint)other_texture);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &attached);
    EXPECT(attached == (GLint)other_rb);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glDeleteFramebuffers(1, &other_fb);
    EXPECT(glGetError() == GL_NO_ERROR);

    // Deleting the bound framebuffer binds the default one.
    glDeleteFramebuffers(1, &fb);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &value);
    EXPECT(value == 0 && !glIsFramebuffer(fb));
    expect_pixels(8, 6, rgba(0, 0, 255, 255), 0, 0, 0, 0, 0);

    // A share group: a context sharing this one sees its renderbuffers (not its framebuffers); another
    // does not.
    EGLContext sharing = eglCreateContext(display, config, context, es2);
    EGLContext apart = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(sharing != EGL_NO_CONTEXT && apart != EGL_NO_CONTEXT);
    GLuint mine = 0;
    glGenFramebuffers(1, &mine);
    glBindFramebuffer(GL_FRAMEBUFFER, mine);
    EXPECT(eglMakeCurrent(display, surface, surface, sharing));
    EXPECT(glIsRenderbuffer(color) && !glIsFramebuffer(mine));
    GLuint theirs = 0;
    glGenFramebuffers(1, &theirs);
    glBindFramebuffer(GL_FRAMEBUFFER, theirs);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    clear_color(1, 0, 1, 1);
    expect_pixels(3, 2, rgba(255, 0, 255, 255), 0, 0, 0, 0, 0);
    // Deleted by the other context, whose bound framebuffer does not hold it: it lives on, nameless, in
    // this context's framebuffer (GL detaches it only from the deleting context's bound framebuffer).
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    glDeleteRenderbuffers(1, &color);
    EXPECT(!glIsRenderbuffer(color));
    EXPECT(eglMakeCurrent(display, surface, surface, sharing));
    EXPECT(!glIsRenderbuffer(color));
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &value);
    EXPECT(value == GL_RENDERBUFFER);
    expect_pixels(3, 2, rgba(255, 0, 255, 255), 0, 0, 0, 0, 0);
    clear_color(0, 1, 0, 1);
    expect_pixels(3, 2, rgba(0, 255, 0, 255), 0, 0, 0, 0, 0);
    EXPECT(eglMakeCurrent(display, surface, surface, apart));
    EXPECT(!glIsRenderbuffer(depth_stencil));
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    EXPECT(glIsRenderbuffer(depth_stencil));

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, sharing) && eglDestroyContext(display, apart) && eglDestroyContext(display, context));
    EXPECT(eglDestroySurface(display, surface) && eglTerminate(display));
    printf("gl objects: ok\n");
    return 0;
}
