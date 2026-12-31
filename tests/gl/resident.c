// Buffers drawn unchanged for several submissions, which a discrete GPU then reads from a copy in its own memory (objects.yugo's
// drawn_storage): after each way of changing one, the next draw shows the new contents. A quad's color is its four
// vertices' (a vertex buffer) or picked by its indices (an index buffer); every pixel is checked, on both targets.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <GLES3/gl31.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define SIZE 8
#define SUBMISSIONS 5                   // more than the three before a copy
#define PADDING 65536                   // bytes past the quad's: a buffer worth copying

static const char *vertex_text =
    "#version 300 es\n"
    "layout(location = 0) in vec4 color;\n"
    "out vec4 v;\n"
    "void main() { int k = gl_VertexID & 3; v = color;\n"
    "    gl_Position = vec4(float(k & 1) * 2.0 - 1.0, float(k >> 1) * 2.0 - 1.0, 0.0, 1.0); }\n";
static const char *fragment_text =
    "#version 300 es\nprecision highp float;\nin vec4 v; out vec4 o;\nvoid main() { o = v; }\n";

static const char *compute_text =
    "#version 310 es\nlayout(local_size_x = 4) in;\nlayout(std430, binding = 0) buffer B { vec4 c[]; };\n"
    "void main() { uint k = gl_LocalInvocationID.x; c[k] = c[k].xzyw; }\n";

static GLuint program_of(int computes) {
    const char *texts[2] = {computes ? compute_text : vertex_text, fragment_text};
    GLuint program = glCreateProgram();
    for (int k = 0; k < (computes ? 1 : 2); k++) {
        GLuint shader = glCreateShader(computes ? GL_COMPUTE_SHADER : k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}

static void draw_and_check(int indexed, const float *color, int line) {
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    if (indexed) glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_INT, NULL); else glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    uint8_t got[SIZE * SIZE * 4];
    glReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, got);
    EXPECT(glGetError() == GL_NO_ERROR);
    for (int i = 0; i < SIZE * SIZE * 4; i++)
        if (got[i] != (uint8_t)(color[i & 3] * 255.0f + 0.5f)) {
            fprintf(stderr, "line %d: byte %d is %u, expected %g\n", line, i, got[i], color[i & 3] * 255.0f);
            exit(1);
        }
}
#define SETTLE(indexed, color) for (int f_ = 0; f_ < SUBMISSIONS; f_++) { draw_and_check(indexed, color, __LINE__); glFlush(); }

static const float colors[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 0, 1}};
static void quad(float *to, int c) { for (int k = 0; k < 4; k++) memcpy(to + 4 * k, colors[c], 16); }

static void vertices(GLuint plain, GLuint compute) {
    const size_t quad_bytes = 64, bytes = quad_bytes + PADDING;
    float *data = calloc(1, bytes);
    GLuint names[2];
    glGenBuffers(2, names);
    glBindBuffer(GL_ARRAY_BUFFER, names[0]);
    quad(data, 0);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, data, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glUseProgram(plain);
    SETTLE(0, colors[0]);

    quad(data, 1);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)quad_bytes, data);
    SETTLE(0, colors[1]);

    float *map = glMapBufferRange(GL_ARRAY_BUFFER, 0, (GLsizeiptr)quad_bytes, GL_MAP_WRITE_BIT);
    EXPECT(map);
    quad(map, 2);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    for (int f = 0; f < 12; f++) { draw_and_check(0, colors[2], __LINE__); glFlush(); }

    // Finished work, so an unsynchronized mapping may write what it read.
    glFinish();
    map = glMapBufferRange(GL_ARRAY_BUFFER, 0, (GLsizeiptr)quad_bytes, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_FLUSH_EXPLICIT_BIT);
    EXPECT(map);
    quad(map, 3);
    glFlushMappedBufferRange(GL_ARRAY_BUFFER, 0, (GLsizeiptr)quad_bytes);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    SETTLE(0, colors[3]);

    glBindBuffer(GL_COPY_READ_BUFFER, names[1]);
    quad(data, 0);
    glBufferData(GL_COPY_READ_BUFFER, (GLsizeiptr)quad_bytes, data, GL_STATIC_DRAW);
    glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_ARRAY_BUFFER, 0, 0, (GLsizeiptr)quad_bytes);
    SETTLE(0, colors[0]);

    quad(data, 1);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)bytes, data, GL_STATIC_DRAW);
    SETTLE(0, colors[1]);

    // Written by a compute shader: each vertex's (0, 1, 0, 1) made (0, 0, 1, 1).
    glUseProgram(compute);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, names[0]);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
    glUseProgram(plain);
    static const float turned[4] = {0, 0, 1, 1};
    SETTLE(0, turned);
    map = glMapBufferRange(GL_ARRAY_BUFFER, 0, (GLsizeiptr)quad_bytes, GL_MAP_READ_BIT);
    EXPECT(map && !memcmp(map, turned, 16) && !memcmp(map + 12, turned, 16));
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    SETTLE(0, turned);

    // Written by a read of pixels: red, green, blue and alpha bytes as the quad's colors.
    glBindBuffer(GL_ARRAY_BUFFER, names[0]);
    glVertexAttribPointer(0, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, NULL);
    memset(data, 255, 16);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)quad_bytes, data);
    static const float white[4] = {1, 1, 1, 1};
    SETTLE(0, white);
    glClearColor(1, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, names[0]);
    glReadPixels(0, 0, 4, 1, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    static const float magenta[4] = {1, 0, 1, 1};
    SETTLE(0, magenta);
    glDeleteBuffers(2, names);
    free(data);
}

static void indices(GLuint plain) {
    // Vertices 4c to 4c + 3 are color c's quad.
    float all[64];
    for (int c = 0; c < 4; c++) quad(all + 16 * c, c);
    const size_t bytes = 16 + PADDING;
    uint32_t *data = calloc(1, bytes);
    GLuint names[2];
    glGenBuffers(2, names);
    glBindBuffer(GL_ARRAY_BUFFER, names[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof all, all, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, names[1]);
    glUseProgram(plain);
    for (uint32_t c = 0; c < 8; c++) {
        for (uint32_t k = 0; k < 4; k++) data[k] = 4 * (c & 3) + k;
        if (c == 0) glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)bytes, data, GL_STATIC_DRAW);
        else if (c & 1) glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, 16, data);
        else {
            void *map = glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, 16, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
            EXPECT(map);
            memcpy(map, data, 16);
            EXPECT(glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER));
        }
        SETTLE(1, colors[c & 3]);
    }
    glDeleteBuffers(2, names);
    free(data);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint attributes[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                                 EGL_ALPHA_SIZE, 8, EGL_NONE};
    const EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE}, version[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, attributes, &config, 1, &count) && count == 1);
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    glViewport(0, 0, SIZE, SIZE);
    GLuint plain = program_of(0), compute = program_of(1);
    vertices(plain, compute);
    indices(plain);
    EXPECT(glGetError() == GL_NO_ERROR);
    printf("resident: passed\n");
    return 0;
}
