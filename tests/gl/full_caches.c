// Draws whose context's caches fill as they are recorded: a new texture, pair of uniform buffers or storage
// buffer a draw fills the 4,096 sets each of those keeps, and three occlusion queries a draw wrap their ring within one
// recording. Every draw has a vertex and an index buffer of its own, all of its objects deleted right after it, so a recording
// let go of midway through a draw reads freed memory. A pixel a draw, every pixel checked.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define SIDE 64
#define CELLS (SIDE * SIDE)
#define DRAWS (CELLS + 700)            // past the 4,096 sets a cache holds

enum { TEXTURES, BLOCKS, STORAGE, QUERIES, KINDS };

static const char *vertex = "#version 310 es\nlayout(location = 0) in vec2 at;\nvoid main() { gl_Position = vec4(at, 0.0, 1.0); }\n";
static const char *fragments[KINDS] = {
    "#version 310 es\nprecision highp float;\nuniform sampler2D s;\nout vec4 color;\nvoid main() { color = texture(s, vec2(0.5)); }\n",
    ("#version 310 es\nprecision highp float;\nlayout(std140, binding = 0) uniform A { vec4 a; };\nlayout(std140, binding = 1) uniform B { vec4 b; };\n"
     "out vec4 color;\nvoid main() { color = a + b; }\n"),
    "#version 310 es\nprecision highp float;\nlayout(std430, binding = 0) readonly buffer A { vec4 a; };\nout vec4 color;\nvoid main() { color = a; }\n",
    "#version 310 es\nprecision highp float;\nuniform vec4 a;\nout vec4 color;\nvoid main() { color = a; }\n",
};

static GLuint program_of(const char *fragment) {
    const char *texts[2] = {vertex, fragment};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}

static uint32_t color_of(int kind, int draw) { return (uint32_t)(draw & 255) | (uint32_t)(draw >> 8) << 8 | (uint32_t)(60 * kind + 20) << 16 | 0xff000000u; }

static void check(int kind, const uint32_t *expected) {
    static uint32_t got[CELLS];
    glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum e = glGetError();
    if (e != GL_NO_ERROR) { fprintf(stderr, "kind %d: GL error 0x%x\n", kind, e); exit(1); }
    for (int i = 0; i < CELLS; i++)
        if (got[i] != expected[i]) {
            fprintf(stderr, "kind %d: pixel (%d, %d): %08x, expected %08x\n", kind, i % SIDE, i / SIDE, got[i], expected[i]);
            exit(1);
        }
}

static void fill(int kind) {
    static uint32_t expected[CELLS];
    memset(expected, 0, sizeof expected);
    GLuint program = program_of(fragments[kind]), queries[3];
    glUseProgram(program);
    GLint place = glGetUniformLocation(program, "a");
    glGenQueries(3, queries);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnableVertexAttribArray(0);
    for (int draw = 0; draw < DRAWS; draw++) {
        int cell = draw % CELLS;
        float x = (float)(cell % SIDE) / (SIDE / 2) - 1, y = (float)(cell / SIDE) / (SIDE / 2) - 1, w = 2.0f / SIDE;
        const float corners[8] = {x, y, x + w, y, x, y + w, x + w, y + w};
        const uint16_t order[6] = {0, 1, 2, 2, 1, 3};
        uint32_t color = color_of(kind, draw);
        float whole[4], half[4];
        for (int k = 0; k < 4; k++) { whole[k] = (float)(color >> (8 * k) & 255) / 255.0f; half[k] = whole[k] / 2; }
        GLuint own[4], texture = 0;
        glGenBuffers(4, own);
        glBindBuffer(GL_ARRAY_BUFFER, own[0]);
        glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, own[1]);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof order, order, GL_STATIC_DRAW);
        if (kind == TEXTURES) {
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &color);
        } else if (kind == QUERIES) {
            glUniform4fv(place, 1, whole);
            // Two that count nothing, each a segment of the pass so far.
            for (int k = 1; k < 3; k++) { glBeginQuery(GL_ANY_SAMPLES_PASSED, queries[k]); glEndQuery(GL_ANY_SAMPLES_PASSED); }
            glBeginQuery(GL_ANY_SAMPLES_PASSED, queries[0]);
        } else {
            GLenum target = kind == BLOCKS ? GL_UNIFORM_BUFFER : GL_SHADER_STORAGE_BUFFER;
            for (int k = 0; k < (kind == BLOCKS ? 2 : 1); k++) {
                glBindBufferBase(target, (GLuint)k, own[2 + k]);
                glBufferData(target, 16, kind == BLOCKS ? half : whole, GL_STATIC_DRAW);
            }
        }
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL);
        if (kind == QUERIES) glEndQuery(GL_ANY_SAMPLES_PASSED);
        glDeleteBuffers(4, own);
        glDeleteTextures(1, &texture);
        expected[cell] = color;
    }
    check(kind, expected);
    if (kind == QUERIES) {
        GLuint passed = 9;
        glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &passed);
        EXPECT(passed == 1);
        glGetQueryObjectuiv(queries[1], GL_QUERY_RESULT, &passed);
        EXPECT(passed == 0);
    }
    glDeleteQueries(3, queries);
    glDeleteProgram(program);
    EXPECT(glGetError() == GL_NO_ERROR);
}

int main(int argc, char **argv) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, SIDE, EGL_HEIGHT, SIDE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    const EGLint es31[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es31);
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glViewport(0, 0, SIDE, SIDE);
    for (int kind = 0; kind < KINDS; kind++) if (argc < 2 || atoi(argv[1]) == kind) fill(kind);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_full_caches: ok");
    return 0;
}
