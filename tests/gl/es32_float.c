// Float render targets in Tezhip's ES 3.x contexts (GL_EXT_color_buffer_float and GL_EXT_float_blend, core of ES
// 3.2), in contexts of ES 3.0, 3.1 and, where its switch is on, 3.2: each of the seven formats as
// a texture and as a renderbuffer, cleared and blended to values outside [0, 1] and read as floats; resolved from four samples;
// copied into textures; its mipmaps made; and what stays refused (reads as bytes, three-component formats, copies between
// float and normalized formats). Then a GL 3.3 core context's mipmaps of formats ES makes none of.
#define EGL_EGLEXT_PROTOTYPES 1
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define FAILS(error) EXPECT(glGetError() == (error))
#define N 8

// A format's components (alpha reads 1 without one), whether they have a sign, and whether its texels filter in ES (which
// glGenerateMipmap needs).
static const struct { GLenum format, base; int components, sign, filters; } formats[7] = {
    {GL_R16F, GL_RED, 1, 1, 1}, {GL_RG16F, GL_RG, 2, 1, 1}, {GL_RGBA16F, GL_RGBA, 4, 1, 1}, {GL_R32F, GL_RED, 1, 1, 0},
    {GL_RG32F, GL_RG, 2, 1, 0}, {GL_RGBA32F, GL_RGBA, 4, 1, 0}, {GL_R11F_G11F_B10F, GL_RGB, 3, 0, 1}};

static GLuint program_of(void) {
    const char *texts[2] = {"#version 300 es\nin vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0); }\n",
        "#version 300 es\nprecision highp float;\nuniform vec4 color;\nout vec4 o;\nvoid main() { o = color; }\n"};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "corner");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}

// Every texel of the read framebuffer is `want`, of format `f`.
static void expect_color(int f, const float want[4], int line) {
    static float got[N * N * 4];
    GLenum error;
    glReadPixels(0, 0, N, N, GL_RGBA, GL_FLOAT, got);
    if ((error = glGetError())) { fprintf(stderr, "line %d: format 0x%x read: error 0x%x\n", line, formats[f].format, error); exit(1); }
    for (int k = 0; k < 4 * N * N; k++) {
        const int c = k % 4;
        const float w = c < formats[f].components ? want[c] : c == 3 ? 1 : 0;
        if (got[k] != w) { fprintf(stderr, "line %d: format 0x%x texel %d component %d: %g, expected %g\n", line, formats[f].format, k / 4, c, got[k], w); exit(1); }
    }
}

static GLuint texture_of(GLenum format, GLenum base, GLenum type, const void *data) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)format, N, N, 0, base, type, data);
    return t;
}
static GLenum attached(GLuint t, GLint level) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, level);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER);
}

static int lists(const char *name) {
    GLint count = 0;
    int seen = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (int k = 0; k < count; k++) seen += !strcmp((const char *)glGetStringi(GL_EXTENSIONS, (GLuint)k), name);
    return seen == 1 && strstr((const char *)glGetString(GL_EXTENSIONS), name) != NULL;
}

static void check_context(GLint location) {
    EXPECT(lists("GL_EXT_color_buffer_float") && lists("GL_EXT_float_blend"));
    GLuint fbs[2];
    glGenFramebuffers(2, fbs);
    glViewport(0, 0, N, N);
    for (int f = 0; f < 7; f++) {
        // Values each format holds exactly.
        const float clear[4] = {-2.5f, 3.0f, 0.25f, 5.0f}, color[4] = {4.5f, -1.0f, 1.5f, -0.5f};
        const float held[4] = {2.5f, 3.0f, 0.25f, 5.0f}, sum[4] = {2.0f, 2.0f, 1.75f, 4.5f}, sum_held[4] = {7.0f, 2.0f, 1.75f, 4.5f};
        const float *base = formats[f].sign ? clear : held, *blended = formats[f].sign ? sum : sum_held;
        const GLenum other = f == 5 ? GL_RGBA16F : GL_RGBA32F;
        const GLuint t = texture_of(formats[f].format, formats[f].base, GL_FLOAT, NULL);
        for (int k = 0; k < 2; k++) {
            GLuint rb = 0;
            glBindFramebuffer(GL_FRAMEBUFFER, fbs[0]);
            if (k == 0) EXPECT(attached(t, 0) == GL_FRAMEBUFFER_COMPLETE);
            else {
                // Four samples, resolved below.
                glGenRenderbuffers(1, &rb);
                glBindRenderbuffer(GL_RENDERBUFFER, rb);
                GLint count = 0;
                glGetInternalformativ(GL_RENDERBUFFER, formats[f].format, GL_SAMPLES, 1, &count);
                EXPECT(count == 4);
                glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, formats[f].format, N, N);
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
                EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
            }
            NO_ERROR();
            glClearBufferfv(GL_COLOR, 0, base);
            if (k == 0) expect_color(f, base, __LINE__);
            glClearColor(base[0], base[1], base[2], base[3]);
            glClear(GL_COLOR_BUFFER_BIT);
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE);
            glUniform4fv(location, 1, color);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glDisable(GL_BLEND);
            NO_ERROR();
            const GLuint resolved = texture_of(formats[f].format, formats[f].base, GL_FLOAT, NULL);
            if (k == 1) {
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbs[1]);
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, resolved, 0);
                glBlitFramebuffer(0, 0, N, N, 0, 0, N, N, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                glBindFramebuffer(GL_FRAMEBUFFER, fbs[1]);
            }
            expect_color(f, blended, __LINE__);
            // As bytes, no.
            uint32_t bytes[N * N];
            glReadPixels(0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
            FAILS(GL_INVALID_OPERATION);
            // The implementation's own pair reads.
            GLint format = 0, type = 0;
            static float room[N * N * 4];
            glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &format);
            glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &type);
            glReadPixels(0, 0, N, N, (GLenum)format, (GLenum)type, room);
            NO_ERROR();
            glDeleteTextures(1, &resolved);
            glDeleteRenderbuffers(1, &rb);
        }
        // Copied into a level of its format, but into no normalized one, nor one of other component sizes.
        glBindFramebuffer(GL_FRAMEBUFFER, fbs[0]);
        EXPECT(attached(t, 0) == GL_FRAMEBUFFER_COMPLETE);
        GLuint copy = 0;
        glGenTextures(1, &copy);
        glBindTexture(GL_TEXTURE_2D, copy);
        glCopyTexImage2D(GL_TEXTURE_2D, 0, formats[f].format, 0, 0, N, N, 0);
        NO_ERROR();
        glCopyTexImage2D(GL_TEXTURE_2D, 1, GL_RED, 0, 0, N / 2, N / 2, 0);
        EXPECT(glGetError() != GL_NO_ERROR);
        glCopyTexImage2D(GL_TEXTURE_2D, 1, GL_R8, 0, 0, N / 2, N / 2, 0);
        FAILS(GL_INVALID_OPERATION);
        glCopyTexImage2D(GL_TEXTURE_2D, 1, other, 0, 0, N / 2, N / 2, 0);
        FAILS(GL_INVALID_OPERATION);
        glBindFramebuffer(GL_FRAMEBUFFER, fbs[1]);
        EXPECT(attached(copy, 0) == GL_FRAMEBUFFER_COMPLETE);
        expect_color(f, blended, __LINE__);
        // Its mipmaps, where it filters: columns of 1 and 3 average to 2 everywhere.
        static float columns[N * N * 4];
        for (int k = 0; k < N * N; k++) for (int c = 0; c < formats[f].components; c++) columns[k * formats[f].components + c] = k % 2 ? 3 : 1;
        glBindTexture(GL_TEXTURE_2D, t);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, N, N, formats[f].base, GL_FLOAT, columns);
        glGenerateMipmap(GL_TEXTURE_2D);
        if (formats[f].filters) {
            NO_ERROR();
            EXPECT(attached(t, 1) == GL_FRAMEBUFFER_COMPLETE);
            float got[4];
            for (int x = 0; x < N / 2; x++) {
                glReadPixels(x, x, 1, 1, GL_RGBA, GL_FLOAT, got);
                for (int c = 0; c < formats[f].components; c++) EXPECT(fabsf(got[c] - 2) < 0.01f);
            }
            NO_ERROR();
        } else FAILS(GL_INVALID_OPERATION);
        glDeleteTextures(1, &copy);
        glDeleteTextures(1, &t);
    }
    // Not renderable: three-component floats but R11F_G11F_B10F, and shared exponents. Nor do float levels take a normalized color.
    const GLenum refused[3] = {GL_RGB16F, GL_RGB32F, GL_RGB9_E5};
    glBindFramebuffer(GL_FRAMEBUFFER, fbs[0]);
    for (int k = 0; k < 3; k++) {
        const GLuint t = texture_of(refused[k], GL_RGB, GL_FLOAT, NULL);
        EXPECT(attached(t, 0) == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
        GLuint rb = 0;
        glGenRenderbuffers(1, &rb);
        glBindRenderbuffer(GL_RENDERBUFFER, rb);
        glRenderbufferStorage(GL_RENDERBUFFER, refused[k], N, N);
        FAILS(GL_INVALID_ENUM);
        glDeleteRenderbuffers(1, &rb);
        glDeleteTextures(1, &t);
    }
    // Clear and blend colors past [0, 1] are kept, and clamped where a target is normalized.
    const GLuint wide = texture_of(GL_RGBA16F, GL_RGBA, GL_FLOAT, NULL), narrow = texture_of(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    for (int k = 0; k < 2; k++) {
        EXPECT(attached(k ? narrow : wide, 0) == GL_FRAMEBUFFER_COMPLETE);
        glClearColor(2, -1, 0.5f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        float kept[4], got[4];
        uint8_t bytes[4];
        glGetFloatv(GL_COLOR_CLEAR_VALUE, kept);
        EXPECT(kept[0] == 2 && kept[1] == -1);
        if (k) { glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, bytes); EXPECT(bytes[0] == 255 && bytes[1] == 0 && abs(bytes[2] - 128) <= 1 && bytes[3] == 255); }
        else { glReadPixels(1, 1, 1, 1, GL_RGBA, GL_FLOAT, got); EXPECT(got[0] == 2 && got[1] == -1 && got[2] == 0.5f && got[3] == 1); }
        // (0.5, 0.5, 0.5, 0.5) by the constant (2, -2, 1, 4).
        const float halves[4] = {0.5f, 0.5f, 0.5f, 0.5f};
        glBlendColor(2, -2, 1, 4);
        glGetFloatv(GL_BLEND_COLOR, kept);
        EXPECT(kept[0] == 2 && kept[1] == -2 && kept[3] == 4);
        glEnable(GL_BLEND);
        glBlendFunc(GL_CONSTANT_COLOR, GL_ZERO);
        glUniform4fv(location, 1, halves);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glDisable(GL_BLEND);
        if (k) { glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, bytes); EXPECT(abs(bytes[0] - 128) <= 1 && bytes[1] == 0 && abs(bytes[2] - 128) <= 1 && abs(bytes[3] - 128) <= 1); }
        else { glReadPixels(1, 1, 1, 1, GL_RGBA, GL_FLOAT, got); EXPECT(got[0] == 1 && got[1] == -1 && got[2] == 0.5f && got[3] == 2); }
        NO_ERROR();
    }
    glDeleteTextures(1, &wide);
    glDeleteTextures(1, &narrow);
    const GLuint plain = texture_of(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(attached(plain, 0) == GL_FRAMEBUFFER_COMPLETE);
    const GLuint level = texture_of(GL_RGBA16F, GL_RGBA, GL_FLOAT, NULL);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, N, N);
    FAILS(GL_INVALID_OPERATION);
    float pixel[4];
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    FAILS(GL_INVALID_OPERATION);
    glDeleteTextures(1, &plain);
    glDeleteTextures(1, &level);
    glDeleteFramebuffers(2, fbs);
    NO_ERROR();
}

// Core's glGenerateMipmap takes every color format: columns of 0 and 1 average to a half (stored encoded, 188 of 255, for sRGB).
static void check_core(void) {
    const struct { GLenum format, base; float half; } made[5] = {{GL_RGBA16F, GL_RGBA, 0.5f}, {GL_RGBA32F, GL_RGBA, 0.5f}, {GL_RGB32F, GL_RGB, 0.5f},
        {GL_RGBA8_SNORM, GL_RGBA, 0.5f}, {GL_SRGB8, GL_RGB, 188 / 255.0f}};
    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    for (int f = 0; f < 5; f++) {
        const int components = made[f].base == GL_RGB ? 3 : 4;
        static float columns[N * N * 4];
        for (int k = 0; k < N * N; k++) for (int c = 0; c < components; c++) columns[k * components + c] = (float)(k % 2);
        const GLuint t = texture_of(made[f].format, made[f].base, GL_FLOAT, columns);
        glGenerateMipmap(GL_TEXTURE_2D);
        NO_ERROR();
        EXPECT(attached(t, 1) == GL_FRAMEBUFFER_COMPLETE);
        for (int x = 0; x < N / 2; x++) {
            float got[3];
            glReadPixels(x, x, 1, 1, GL_RGB, GL_FLOAT, got);
            for (int c = 0; c < 3; c++) EXPECT(fabsf(got[c] - made[f].half) < 0.01f);
        }
        NO_ERROR();
        glDeleteTextures(1, &t);
    }
    glDeleteFramebuffers(1, &fb);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, N, EGL_HEIGHT, N, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);
    const char *unfinished = getenv("TEZHIP_GL_UNFINISHED");
    for (EGLint minor = 0; minor <= (unfinished && atoi(unfinished) == 2 ? 2 : 1); minor++) {
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, minor, EGL_NONE};
        EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
        EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
        static const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
        GLuint vertex_array = 0, buffer = 0;
        glGenVertexArrays(1, &vertex_array);
        glBindVertexArray(vertex_array);
        glGenBuffers(1, &buffer);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
        glEnableVertexAttribArray(0);
        const GLuint program = program_of();
        glUseProgram(program);
        check_context(glGetUniformLocation(program, "color"));
        EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) && eglDestroyContext(display, context));
    }
    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint desktop[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
    EXPECT(eglChooseConfig(display, desktop, &config, 1, &found) && found == 1);
    const EGLint core[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, core);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
    check_core();
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) && eglDestroyContext(display, context));
    EXPECT(eglTerminate(display));
    puts("gl_es32_float: ok");
    return 0;
}
