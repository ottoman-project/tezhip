// Tezhip's ES 3.1 framebuffers without attachments: glFramebufferParameteri's size and samples, which draws
// rasterize over, their fragments counted and placed by a storage buffer (each pixel once, none past the size, multisampled
// coverage where a pixel's center is missed), on a framebuffer resized, given an attachment and left without one again; the
// queries, completeness and errors. With them ES 3.1's indexed boolean queries and limits, and a texture unit past ES 3.0's 32.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected %s\n", __FILE__, __LINE__, e, #wanted); exit(1); } } while (0)
#define SAME(got, wanted) do { long g_ = (long)(got), w_ = (long)(wanted); if (g_ != w_) { fprintf(stderr, "%s:%d: %s is %ld, expected %ld\n", __FILE__, __LINE__, #got, g_, w_); exit(1); } } while (0)
#define MOST 64

#define COMMANDS(X) \
    X(PFNGLFRAMEBUFFERPARAMETERIPROC, glFramebufferParameteri) X(PFNGLGETFRAMEBUFFERPARAMETERIVPROC, glGetFramebufferParameteriv) \
    X(PFNGLGETBOOLEANI_VPROC, glGetBooleani_v) X(PFNGLMEMORYBARRIERPROC, glMemoryBarrier)
#define DECLARE(type, name) static type p_##name;
COMMANDS(DECLARE)

static GLuint program_of(const char *vertex, const char *other) {
    GLuint program = glCreateProgram();
    const char *texts[2] = {vertex, other};
    for (int k = 0; k < 2; k++) {
        if (!texts[k]) continue;
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : vertex ? GL_FRAGMENT_SHADER : GL_COMPUTE_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint status = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    if (!status) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    NO_ERROR();
    return program;
}

static GLuint results;
static GLint parameter(GLenum name) { GLint v = -9; p_glGetFramebufferParameteriv(GL_FRAMEBUFFER, name, &v); NO_ERROR(); return v; }
static GLint integer(GLenum name) { GLint v = -9; glGetIntegerv(name, &v); NO_ERROR(); return v; }

// Draws a rectangle in pixels of a `width` by `height` framebuffer and checks that the fragments are the pixels [0, columns) by
// [0, rows), each shaded once (or, on a multisampled framebuffer, up to once a sample: GL names only the least, and Apple's GPUs
// run a fragment stage that writes memory for each sample covered).
static void drawn(int line, GLuint program, int width, int height, float right, float top, int columns, int rows) {
    static uint32_t counts[MOST * MOST];
    GLint samples = integer(GL_SAMPLES);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    memset(counts, 0, sizeof counts);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof counts, counts);
    glUseProgram(program);
    glUniform2f(glGetUniformLocation(program, "corner"), right / (float)width * 2.0f, top / (float)height * 2.0f);
    glViewport(0, 0, width, height);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    const uint32_t *mapped = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof counts, GL_MAP_READ_BIT);
    EXPECT(mapped != NULL);
    memcpy(counts, mapped, sizeof counts);
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    NO_ERROR();
    for (int y = 0; y < MOST; y++)
        for (int x = 0; x < MOST; x++) {
            uint32_t wanted = x < columns && y < rows, got = counts[y * MOST + x];
            if (got < wanted || got > wanted * (uint32_t)(samples ? samples : 1)) {
                fprintf(stderr, "line %d: pixel %d, %d shaded %u times, expected %u\n", line, x, y, counts[y * MOST + x], wanted);
                exit(1);
            }
        }
}
#define DRAWN(...) drawn(__LINE__, __VA_ARGS__)

static void sized(GLint width, GLint height, GLint samples) {
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_WIDTH, width);
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_HEIGHT, height);
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_SAMPLES, samples);
    NO_ERROR();
}

static void framebuffers(void) {
    GLuint f = 0, color = 0;
    glGenFramebuffers(1, &f);
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_WIDTH, 4); ERROR_IS(GL_INVALID_OPERATION);
    GLint v = -9;
    p_glGetFramebufferParameteriv(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_WIDTH, &v); ERROR_IS(GL_INVALID_OPERATION);
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    EXPECT(parameter(GL_FRAMEBUFFER_DEFAULT_WIDTH) == 0 && parameter(GL_FRAMEBUFFER_DEFAULT_HEIGHT) == 0);
    EXPECT(parameter(GL_FRAMEBUFFER_DEFAULT_SAMPLES) == 0 && parameter(GL_FRAMEBUFFER_DEFAULT_FIXED_SAMPLE_LOCATIONS) == 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_WIDTH, 37);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
    GLuint program = program_of("#version 310 es\nuniform vec2 corner;\n"
        "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * corner - 1.0, 0, 1); }\n",
        "#version 310 es\nprecision highp float;\nlayout(std430, binding = 0) buffer B { uint counts[]; };\nout vec4 unused;\n"
        "void main() { ivec2 p = ivec2(gl_FragCoord.xy); atomicAdd(counts[p.y * 64 + p.x], 1u); unused = vec4(1); }\n");
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); ERROR_IS(GL_INVALID_FRAMEBUFFER_OPERATION);
    glGenBuffers(1, &results);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    glBufferData(GL_SHADER_STORAGE_BUFFER, MOST * MOST * 4, NULL, GL_DYNAMIC_READ);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);

    sized(37, 23, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    EXPECT(parameter(GL_FRAMEBUFFER_DEFAULT_WIDTH) == 37 && parameter(GL_FRAMEBUFFER_DEFAULT_HEIGHT) == 23 && integer(GL_SAMPLES) == 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    NO_ERROR();
    DRAWN(program, 37, 23, 37, 23, 37, 23);
    DRAWN(program, 37, 23, 11, 5, 11, 5);
    // A viewport past the framebuffer: only its pixels.
    DRAWN(program, 64, 64, 64, 64, 37, 23);
    // A rectangle that ends before column 9's centers, but past its left samples.
    DRAWN(program, 37, 23, 9.45f, 23, 9, 23);
    sized(37, 23, 4);
    EXPECT(integer(GL_SAMPLES) == 4 && integer(GL_SAMPLE_BUFFERS) == 1);
    DRAWN(program, 37, 23, 9.45f, 23, 10, 23);
    sized(20, 50, 0);
    DRAWN(program, 64, 64, 64, 64, 20, 50);

    // An attachment's size and samples replace the defaults, and leave them as they were.
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 8, 6);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    DRAWN(program, 64, 64, 64, 64, 8, 6);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, 0);
    DRAWN(program, 64, 64, 64, 64, 20, 50);
    uint32_t pixel = 0;
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel); ERROR_IS(GL_INVALID_OPERATION);

    GLint widest = integer(GL_MAX_FRAMEBUFFER_WIDTH), tallest = integer(GL_MAX_FRAMEBUFFER_HEIGHT), most = integer(GL_MAX_FRAMEBUFFER_SAMPLES);
    EXPECT(widest >= 2048 && tallest >= 2048 && most >= 4);
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_WIDTH, widest + 1); ERROR_IS(GL_INVALID_VALUE);
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_HEIGHT, -1); ERROR_IS(GL_INVALID_VALUE);
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_SAMPLES, most + 1); ERROR_IS(GL_INVALID_VALUE);
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_SAMPLES, 1); ERROR_IS(GL_INVALID_ENUM);
    p_glFramebufferParameteri(GL_TEXTURE_2D, GL_FRAMEBUFFER_DEFAULT_WIDTH, 1); ERROR_IS(GL_INVALID_ENUM);
    p_glGetFramebufferParameteriv(GL_FRAMEBUFFER, GL_SAMPLES, &v); ERROR_IS(GL_INVALID_ENUM);
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_FIXED_SAMPLE_LOCATIONS, GL_TRUE);
    EXPECT(parameter(GL_FRAMEBUFFER_DEFAULT_FIXED_SAMPLE_LOCATIONS) == 1);
    sized(widest, tallest, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &f);
    glDeleteRenderbuffers(1, &color);
    glDeleteProgram(program);
    NO_ERROR();
}

static void queries(void) {
    GLboolean b = 9;
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, results);
    p_glGetBooleani_v(GL_SHADER_STORAGE_BUFFER_BINDING, 2, &b);
    NO_ERROR();
    EXPECT(b == GL_TRUE);
    p_glGetBooleani_v(GL_SHADER_STORAGE_BUFFER_BINDING, 3, &b);
    NO_ERROR();
    EXPECT(b == GL_FALSE);
    EXPECT(integer(GL_MAX_COMPUTE_SHARED_MEMORY_SIZE) >= 16384 && integer(GL_MAX_COMPUTE_UNIFORM_COMPONENTS) >= 512);
    EXPECT(integer(GL_MAX_SHADER_STORAGE_BLOCK_SIZE) >= 1 << 27 && integer(GL_MIN_PROGRAM_TEXTURE_GATHER_OFFSET) <= -8);
    EXPECT(integer(GL_MAX_PROGRAM_TEXTURE_GATHER_OFFSET) >= 7);

    // The last texture unit samples as the first does.
    GLint units = integer(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS);
    EXPECT(units >= 48);
    GLuint textures[2];
    glGenTextures(2, textures);
    for (int k = 0; k < 2; k++) {
        const uint8_t texel[4] = {(uint8_t)(50 + 100 * k), 0, 0, 255};
        glActiveTexture(GL_TEXTURE0 + (GLenum)(k ? units - 1 : 0));
        glBindTexture(GL_TEXTURE_2D, textures[k]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    }
    GLuint program = program_of("#version 310 es\nvoid main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }\n",
        "#version 310 es\nprecision highp float;\nuniform sampler2D first, last;\nout vec4 c;\n"
        "void main() { c = vec4(texture(first, vec2(0.5)).r, texture(last, vec2(0.5)).r, 0, 1); }\n");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "last"), units - 1);
    glViewport(0, 0, 16, 16);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    uint8_t pixel[4] = {0};
    glReadPixels(3, 3, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    NO_ERROR();
    if (pixel[0] != 50 || pixel[1] != 150) { fprintf(stderr, "units read %d and %d, expected 50 and 150\n", pixel[0], pixel[1]); exit(1); }
    glUniform1i(glGetUniformLocation(program, "last"), units); ERROR_IS(GL_INVALID_VALUE);
    glActiveTexture(GL_TEXTURE0 + (GLenum)units); ERROR_IS(GL_INVALID_ENUM);
    glDeleteTextures(2, textures);
}

static void refused(void) {
    GLuint f = 0;
    GLint v = 0;
    glGenFramebuffers(1, &f);
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    p_glFramebufferParameteri(GL_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_WIDTH, 4); ERROR_IS(GL_INVALID_OPERATION);
    glGetIntegerv(GL_MAX_FRAMEBUFFER_WIDTH, &v); ERROR_IS(GL_INVALID_ENUM);
}

int main(void) {
#define LOAD(type, name) p_##name = (type)eglGetProcAddress(#name); EXPECT(p_##name);
    COMMANDS(LOAD)
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_ES_API));
    EGLConfig config;
    EGLint count = 0;
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_RED_SIZE, 8, EGL_NONE};
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    EGLSurface surface = eglCreatePbufferSurface(display, config, (EGLint[]){EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE});
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE});
    EXPECT(surface && context && eglMakeCurrent(display, surface, surface, context));
    GLuint vertices = 0;
    glGenVertexArrays(1, &vertices);
    glBindVertexArray(vertices);
    framebuffers();
    queries();
    EGLContext older = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE});
    EXPECT(older && eglMakeCurrent(display, surface, surface, older));
    refused();
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(display);
    puts("ok");
    return 0;
}
