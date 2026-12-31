// Tezhip's buffer mappings and copies, in ES 3.0 and GL 3.3 core contexts,
// every pixel checked: a draw queued before a write mapping reads the buffer's old contents (the left half) and one after
// it the new (the right half), for a plain write, a whole-buffer invalidation and an explicitly flushed write; an
// unsynchronized write past what a queued draw reads; a read mapping; glCopyBufferSubData between buffers and within one;
// a uniform buffer written through mappings between draws; desktop's glMapBuffer; the mapping queries and errors (a
// draw from a mapped buffer among them).
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#ifndef GL_WRITE_ONLY
#define GL_WRITE_ONLY 0x88B9
#endif
#ifndef GL_BUFFER_ACCESS
#define GL_BUFFER_ACCESS 0x88BB
#endif
typedef void *(*MapBuffer)(GLenum, GLenum);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define W 8
#define H 4

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

// Every pixel: the left half `left`, the right half `right`.
static void check(uint32_t left, uint32_t right, int line) {
    uint32_t got[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum e = glGetError();
    if (e != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, e); exit(1); }
    for (int i = 0; i < W * H; i++) {
        uint32_t expected = (i % W) < W / 2 ? left : right;
        if (got[i] != expected) { fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % W, i / W, got[i], expected); exit(1); }
    }
}

static GLuint program_of(const char *vs_text, const char *fs_text) {
    const char *texts[2] = {vs_text, fs_text};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "position");
    glBindAttribLocation(program, 1, "color");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    return program;
}

// The left half's quad (a strip), moved right by `offset`; each vertex's color from attribute 1.
static const char *colored_vertex =
    "#version 300 es\n"
    "in vec2 position;\n"
    "in vec4 color;\n"
    "uniform float offset;\n"
    "out vec4 v;\n"
    "void main() { v = color; gl_Position = vec4(position.x + offset, position.y, 0.0, 1.0); }\n";
static const char *colored_fragment =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec4 v;\n"
    "out vec4 color;\n"
    "void main() { color = v; }\n";

// Four vertices of one color.
static void colors(float *out, float r, float g, float b) {
    for (int k = 0; k < 4; k++) { out[4 * k] = r; out[4 * k + 1] = g; out[4 * k + 2] = b; out[4 * k + 3] = 1; }
}

static GLint offset_uniform;

// Draws the quad on the left (`right` 0) or right half.
static void draw(int right) {
    glUniform1f(offset_uniform, right ? 1.0f : 0.0f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void clear(void) {
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
}

static const uint32_t red = 0xff0000ffu, green = 0xff00ff00u, blue = 0xffff0000u, yellow = 0xff00ffffu, magenta = 0xffff00ffu,
    white = 0xffffffffu;

static void es3(void) {
    GLuint program = program_of(colored_vertex, colored_fragment);
    glUseProgram(program);
    offset_uniform = glGetUniformLocation(program, "offset");
    GLuint buffers[5];
    glGenBuffers(5, buffers);
    const float corners[8] = {-1, -1, 0, -1, -1, 1, 0, 1};
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    float values[32];
    colors(values, 1, 0, 0);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, 16 * sizeof(float), values, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(1);
    NO_ERROR();

    // A write mapping after a queued draw: the draw keeps reading red.
    clear();
    draw(0);
    float *mapped = glMapBufferRange(GL_ARRAY_BUFFER, 0, 16 * sizeof(float), GL_MAP_WRITE_BIT);
    EXPECT(mapped != NULL);
    colors(mapped, 0, 1, 0);
    GLint value = 0;
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_MAPPED, &value); EXPECT(value == 1);
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_ACCESS_FLAGS, &value); EXPECT(value == GL_MAP_WRITE_BIT);
    GLint64 wide = 0;
    glGetBufferParameteri64v(GL_ARRAY_BUFFER, GL_BUFFER_MAP_LENGTH, &wide); EXPECT(wide == 64);
    void *pointer = NULL;
    glGetBufferPointerv(GL_ARRAY_BUFFER, GL_BUFFER_MAP_POINTER, &pointer); EXPECT(pointer == mapped);
    // Mapped: not drawn from, not written by glBufferSubData, not mapped again.
    draw(1);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glBufferSubData(GL_ARRAY_BUFFER, 0, 4, values);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 0, 4, GL_MAP_READ_BIT) == NULL && glGetError() == GL_INVALID_OPERATION);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    draw(1);
    check(red, green, __LINE__);

    // Mappings of a buffer a queued draw reads that write none or some of their bytes: the others keep what they held.
    for (int k = 0; k < 2; k++) {
        clear();
        draw(0);
        const float *kept = mapped = glMapBufferRange(GL_ARRAY_BUFFER, 0, 16 * sizeof(float), k ? GL_MAP_WRITE_BIT : GL_MAP_READ_BIT | GL_MAP_WRITE_BIT);
        EXPECT(mapped != NULL);
        if (k == 0) EXPECT(kept[0] == 0 && kept[1] == 1 && kept[14] == 0 && kept[15] == 1);
        mapped[0] = 0;
        EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
        draw(1);
        check(green, green, __LINE__);
    }
    // ... and so do the bytes between a read's rows in a pixel pack buffer a queued draw reads.
    glBindBuffer(GL_PIXEL_PACK_BUFFER, buffers[2]);
    glBufferData(GL_PIXEL_PACK_BUFFER, 128, NULL, GL_STREAM_READ);
    colors(values, 0, 0, 1);
    colors(values + 16, 0, 0, 1);
    glBufferSubData(GL_PIXEL_PACK_BUFFER, 0, 128, values);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[2]);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    draw(0);
    glPixelStorei(GL_PACK_ROW_LENGTH, 4);
    glReadPixels(W / 2, 0, 1, 2, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    draw(0);                            // read again after this one: the same rows
    glReadPixels(W / 2, 0, 1, 2, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    const uint32_t *rows = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, 128, GL_MAP_READ_BIT);
    EXPECT(rows != NULL && rows[0] == green && rows[4] == green);
    for (int k = 0; k < 32; k++) if (k != 0 && k != 4) EXPECT(!memcmp(&rows[k], &values[k], 4));
    EXPECT(glUnmapBuffer(GL_PIXEL_PACK_BUFFER));
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    NO_ERROR();

    // A read mapping: the green just written.
    const float *read = glMapBufferRange(GL_ARRAY_BUFFER, 16, 16, GL_MAP_READ_BIT);
    EXPECT(read != NULL && read[0] == 0 && read[1] == 1 && read[3] == 1);
    glGetBufferParameteri64v(GL_ARRAY_BUFFER, GL_BUFFER_MAP_OFFSET, &wide); EXPECT(wide == 16);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    NO_ERROR();

    // The whole buffer invalidated: blue after the green draw.
    clear();
    draw(0);
    mapped = glMapBufferRange(GL_ARRAY_BUFFER, 0, 16 * sizeof(float), GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
    EXPECT(mapped != NULL);
    colors(mapped, 0, 0, 1);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    draw(1);
    check(green, blue, __LINE__);

    // An explicitly flushed write of part of the buffer (the last two vertices white): the strip's last triangle white.
    clear();
    draw(0);
    mapped = glMapBufferRange(GL_ARRAY_BUFFER, 32, 32, GL_MAP_WRITE_BIT | GL_MAP_FLUSH_EXPLICIT_BIT);
    EXPECT(mapped != NULL);
    for (int k = 0; k < 8; k++) mapped[k] = 1;
    glFlushMappedBufferRange(GL_ARRAY_BUFFER, 0, 32);
    NO_ERROR();
    glFlushMappedBufferRange(GL_ARRAY_BUFFER, 16, 32);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    // Every vertex of the right quad's colors: blue, blue, white, white: no pixel is all one; read the mapping back instead.
    mapped = glMapBufferRange(GL_ARRAY_BUFFER, 0, 64, GL_MAP_READ_BIT);
    EXPECT(mapped != NULL && mapped[2] == 1 && mapped[8] == 1 && mapped[12] == 1 && mapped[0] == 0);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    // Back to one color for the draws below.
    colors(values, 1, 1, 0);
    glBufferSubData(GL_ARRAY_BUFFER, 0, 64, values);

    // Unsynchronized: two quads' colors in one buffer, the second written in place after a draw reads the first.
    colors(values, 1, 1, 0);
    colors(values + 16, 0, 0, 0);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[2]);
    glBufferData(GL_ARRAY_BUFFER, 32 * sizeof(float), values, GL_STREAM_DRAW);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    clear();
    draw(0);
    mapped = glMapBufferRange(GL_ARRAY_BUFFER, 64, 64, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    EXPECT(mapped != NULL);
    colors(mapped, 1, 0, 1);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, (const void *)64);
    draw(1);
    check(yellow, magenta, __LINE__);

    // Copies: buffer 2's magenta into buffer 3; within buffer 2, its yellow over its magenta.
    glBindBuffer(GL_COPY_READ_BUFFER, buffers[2]);
    glBindBuffer(GL_COPY_WRITE_BUFFER, buffers[3]);
    glBufferData(GL_COPY_WRITE_BUFFER, 128, NULL, GL_STATIC_COPY);
    glGetIntegerv(GL_COPY_WRITE_BUFFER_BINDING, &value); EXPECT(value == (GLint)buffers[3]);
    clear();
    glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 64, 0, 64);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[3]);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    draw(0);
    glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_READ_BUFFER, 0, 64, 64);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[2]);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, (const void *)64);
    draw(1);
    check(magenta, yellow, __LINE__);
    glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_READ_BUFFER, 0, 32, 64);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 100, 0, 64);
    EXPECT(glGetError() == GL_INVALID_VALUE);

    // Errors: no access, a read that invalidates or is unsynchronized, a flushed read, past the end, a zero length (ES 3.0's
    // GL_INVALID_OPERATION), unmapping what is not mapped, flushing a mapping without the flag.
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, 0) == NULL && glGetError() == GL_INVALID_OPERATION);
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, GL_MAP_READ_BIT | GL_MAP_INVALIDATE_RANGE_BIT) == NULL && glGetError() == GL_INVALID_OPERATION);
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, GL_MAP_READ_BIT | GL_MAP_UNSYNCHRONIZED_BIT) == NULL && glGetError() == GL_INVALID_OPERATION);
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, GL_MAP_READ_BIT | GL_MAP_FLUSH_EXPLICIT_BIT) == NULL && glGetError() == GL_INVALID_OPERATION);
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 64, 128, GL_MAP_WRITE_BIT) == NULL && glGetError() == GL_INVALID_VALUE);
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 0, 0, GL_MAP_WRITE_BIT) == NULL && glGetError() == GL_INVALID_OPERATION);
    EXPECT(!glUnmapBuffer(GL_ARRAY_BUFFER) && glGetError() == GL_INVALID_OPERATION);
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, GL_MAP_WRITE_BIT) != NULL);
    glFlushMappedBufferRange(GL_ARRAY_BUFFER, 0, 16);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    // glBufferData unmaps; glCopyBufferSubData refuses a mapped buffer.
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, GL_MAP_WRITE_BIT) == NULL && glGetError() == GL_INVALID_OPERATION);
    glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, 16);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glBufferData(GL_ARRAY_BUFFER, 128, NULL, GL_STREAM_DRAW);
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_MAPPED, &value); EXPECT(value == 0);
    NO_ERROR();

    // A uniform buffer written through mappings between draws: each draw reads its own color.
    static const char *block_vertex =
        "#version 300 es\n"
        "in vec2 position;\n"
        "uniform float offset;\n"
        "void main() { gl_Position = vec4(position.x + offset, position.y, 0.0, 1.0); }\n";
    static const char *block_fragment =
        "#version 300 es\n"
        "precision mediump float;\n"
        "uniform Tint { vec4 tint; };\n"
        "out vec4 color;\n"
        "void main() { color = tint; }\n";
    GLuint tinted = program_of(block_vertex, block_fragment);
    glUseProgram(tinted);
    offset_uniform = glGetUniformLocation(tinted, "offset");
    glBindBuffer(GL_UNIFORM_BUFFER, buffers[4]);
    glBufferData(GL_UNIFORM_BUFFER, 16, NULL, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, buffers[4]);
    clear();
    for (int k = 0; k < 2; k++) {
        float *tint = glMapBufferRange(GL_UNIFORM_BUFFER, 0, 16, GL_MAP_WRITE_BIT);
        EXPECT(tint != NULL);
        tint[0] = (float)k; tint[1] = 1; tint[2] = (float)(1 - k); tint[3] = 1;
        EXPECT(glUnmapBuffer(GL_UNIFORM_BUFFER));
        draw(k);
    }
    check(rgba(0, 255, 255, 255), yellow, __LINE__);
    (void)red;
    (void)white;
}

// GL 3.3 core: glMapBuffer, GL_BUFFER_ACCESS, a zero-length range (desktop's GL_INVALID_VALUE).
static const char *core_vertex =
    "#version 330 core\n"
    "layout(location = 0) in vec2 position;\n"
    "layout(location = 1) in vec4 color;\n"
    "uniform float offset;\n"
    "out vec4 v;\n"
    "void main() { v = color; gl_Position = vec4(position.x + offset, position.y, 0, 1); }\n";
static const char *core_fragment =
    "#version 330 core\n"
    "in vec4 v;\n"
    "out vec4 color;\n"
    "void main() { color = v; }\n";

static void core33(void) {
    // Desktop core draws with a vertex array object bound.
    GLuint vertex_array = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    GLuint program = program_of(core_vertex, core_fragment);
    glUseProgram(program);
    offset_uniform = glGetUniformLocation(program, "offset");
    GLuint buffers[2];
    glGenBuffers(2, buffers);
    const float corners[8] = {-1, -1, 0, -1, -1, 1, 0, 1};
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, 64, NULL, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(1);
    MapBuffer map = (MapBuffer)eglGetProcAddress("glMapBuffer");
    EXPECT(map != NULL);
    float *mapped = map(GL_ARRAY_BUFFER, GL_WRITE_ONLY);
    EXPECT(mapped != NULL);
    colors(mapped, 1, 0, 0);
    GLint value = 0;
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_ACCESS, &value); EXPECT(value == GL_WRITE_ONLY);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    clear();
    draw(0);
    mapped = map(GL_ARRAY_BUFFER, GL_WRITE_ONLY);
    colors(mapped, 0, 1, 0);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    draw(1);
    check(red, green, __LINE__);
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 0, 0, GL_MAP_WRITE_BIT) == NULL && glGetError() == GL_INVALID_VALUE);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                             EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);

    // ES 2.0 has no mappings.
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext old = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(old != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, old));
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, 16, NULL, GL_STATIC_DRAW);
    EXPECT(glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, GL_MAP_WRITE_BIT) == NULL && glGetError() == GL_INVALID_OPERATION);

    const EGLint es3_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glViewport(0, 0, W, H);
    es3();

    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
    glViewport(0, 0, W, H);
    core33();

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_mapping: ok");
    return 0;
}
