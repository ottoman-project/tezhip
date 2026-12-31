// What the GL frontend keeps between draws, and lets go of when it changes, every pixel
// checked against an image computed here:
// - triangles turned to their last vertex for flat inputs (draw.yugo's turned_copy and turned_pattern): lists of more than
//   256 indices of 16 and 32 bits at two phases of one buffer, drawn until their turned copy is taken, then rewritten
//   (glBufferSubData, a mapping, glBufferData) and drawn again; a long restarted strip; lists of vertices long enough to grow
//   the pattern; and draws captured by transform feedback between them, their captured order GL's (GL 3.3 core, Metal);
// - vertex bindings and uniform block bindings, each kept while the other's buffer is written, and a buffer read as both;
// - bindings of a name another context of the share group deleted and made again;
// - textures (RGB from client memory and an unpack buffer, whole and in part), buffers and programs a second thread loads
//   while this one draws from buffers it rewrites, each drawn here once its fence is waited for.
#define EGL_EGLEXT_PROTOTYPES 1
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define W 32
#define H 32
#define CELLS (W / 4 * (H / 4))         // cells of 4 by 4 pixels, two triangles each: lower-left and upper-right

static EGLDisplay display;
static EGLSurface surface;
static int metal;
static uint32_t expected[W * H];

static uint32_t color_of(unsigned id) { return (id & 255) | (((id >> 8) + 100u) << 8) | (200u << 16) | (255u << 24); }

static void clear(void) {
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    memset(expected, 0, sizeof expected);
}

static void check(int line) {
    uint32_t got[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum e = glGetError();
    if (e != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, e); exit(1); }
    for (int i = 0; i < W * H; i++)
        if (got[i] != expected[i]) {
            fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % W, i / W, got[i], expected[i]);
            exit(1);
        }
}

static GLuint program_of(const char *vs_text, const char *fs_text) {
    const char *texts[2] = {vs_text, fs_text};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        GLint compiled = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (!compiled) {
            char log[4096];
            glGetShaderInfoLog(shader, sizeof log, NULL, log);
            fprintf(stderr, "a shader did not compile:\n%s\n%s\n", texts[k], log);
            exit(1);
        }
        glAttachShader(program, shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}

// Six vertices a cell, no two sharing an id: triangle t of cell c is vertices 6c + 3t to 6c + 3t + 2. The diagonal lies a
// little off the pixel centers.
#define VERTICES (6 * CELLS)
typedef struct { float x, y; uint32_t id; } Vertex;
static Vertex vertices[VERTICES];

static void make_vertices(void) {
    static const float corner[6][2] = {{0, 0}, {4.25f, 0}, {0, 4.25f}, {4, 4}, {0, 4}, {4, 0}};
    for (int c = 0; c < CELLS; c++)
        for (int k = 0; k < 6; k++)
            vertices[6 * c + k] = (Vertex){(float)(c % (W / 4) * 4) + corner[k][0], (float)(c / (W / 4) * 4) + corner[k][1], (uint32_t)(6 * c + k)};
}

// The pixels of triangle `t` of cell `c` colored by vertex `id`. The upper-right one (t 1) is drawn over by the lower-left
// one's diagonal: pixels with x + y < 4 (centers x + y + 1 < 4.25) are the lower-left's alone when both are drawn, upper
// first; a cell's triangles are listed upper first below.
static void paint(int c, int t, unsigned id) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            int lower = x + y < 4 && (float)(x + y) + 1.0f < 4.25f;
            if (t == 0 ? lower : !lower) expected[(c / (W / 4) * 4 + y) * W + c % (W / 4) * 4 + x] = color_of(id);
        }
}

static const char *flat_vertex =
    "#version 300 es\n"
    "layout(location = 0) in vec2 corner;\n"
    "layout(location = 1) in uint id;\n"
    "flat out uint v;\n"
    "void main() { v = id; gl_Position = vec4(corner / 16.0 - 1.0, 0.0, 1.0); }\n";
static const char *flat_fragment =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "flat in uint v;\n"
    "out vec4 color;\n"
    "void main() { color = vec4(float(v & 255u), float((v >> 8) + 100u), 200.0, 255.0) / 255.0; }\n";

static const char *core_vertex =
    "#version 330 core\n"
    "layout(location = 0) in vec2 corner;\n"
    "layout(location = 1) in uint id;\n"
    "flat out uint v;\n"
    "void main() { v = id; gl_Position = vec4(corner / 16.0 - 1.0, 0.0, 1.0); }\n";
static const char *core_fragment =
    "#version 330 core\n"
    "flat in uint v;\n"
    "out vec4 color;\n"
    "void main() { color = vec4(float(v & 255u), float((v >> 8) + 100u), 200.0, 255.0) / 255.0; }\n";

// Cell c's upper triangle then its lower one as indices, triangle t's corners started at `turn[2c + t]`.
static uint8_t turn[2 * CELLS];
static unsigned index_at(int k) {
    int c = k / 6, t = 1 - k % 6 / 3;
    return (unsigned)(6 * c + 3 * t + (k % 3 + turn[2 * c + t]) % 3);
}
static void paint_list(void) {
    for (int c = 0; c < CELLS; c++) for (int t = 0; t < 2; t++) paint(c, t, (unsigned)(6 * c + 3 * t + (2 + turn[2 * c + t]) % 3));
}

static void fill(void *to, int wide) {
    for (int k = 0; k < VERTICES; k++) { if (wide) ((uint32_t *)to)[k] = index_at(k); else ((uint16_t *)to)[k] = (uint16_t)index_at(k); }
}

static void turned_lists(int wide) {
    const GLenum type = wide ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
    const size_t size = wide ? 4 : 2;
    // Two lists at different phases (index 1, and past it at 1 + VERTICES + 1), the second's triangles turned one on.
    const size_t first[2] = {size, (VERTICES + 2) * size}, bytes = (2 * VERTICES + 2) * size;
    uint8_t turns[2][2 * CELLS];
    static uint32_t storage[2 * VERTICES + 2];
    uint8_t *data = (uint8_t *)storage;
    memset(data, 0, bytes);
    for (int l = 0; l < 2; l++) {
        for (int k = 0; k < 2 * CELLS; k++) turns[l][k] = (uint8_t)((k + l) % 3);
        memcpy(turn, turns[l], sizeof turn);
        fill(data + first[l], wide);
    }
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)bytes, data, GL_STATIC_DRAW);
    // (Each list VERTICES indices of a buffer of twice that: enough draws in a row that its copy is made, past turned_copy_after.)
    static const int order[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0};
    for (int change = 0; change < 4; change++) {
        for (size_t k = 0; k < sizeof order / sizeof order[0]; k++) {
            clear();
            glDrawElements(GL_TRIANGLES, VERTICES, type, (const void *)(uintptr_t)first[order[k]]);
            memcpy(turn, turns[order[k]], sizeof turn);
            paint_list();
            check(__LINE__);
        }
        // Both lists' triangles turned on again, written three ways.
        for (int l = 0; l < 2; l++) {
            for (int k = 0; k < 2 * CELLS; k++) turns[l][k] = (uint8_t)((turns[l][k] + 1 + k % 2) % 3);
            memcpy(turn, turns[l], sizeof turn);
            fill(data + first[l], wide);
        }
        if (change == 0) glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, data);
        else if (change == 1) {
            void *to = glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
            EXPECT(to != NULL);
            memcpy(to, data, bytes);
            EXPECT(glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER));
        } else glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)bytes, data, GL_STATIC_DRAW);
    }
}

static void turned(void) {
    const GLuint program = program_of(flat_vertex, flat_fragment);
    GLuint array = 0, buffers[2];
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenBuffers(2, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), NULL);
    glVertexAttribIPointer(1, 1, GL_UNSIGNED_INT, sizeof(Vertex), (const void *)8);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
    glUseProgram(program);
    turned_lists(0);
    turned_lists(1);

    // A strip of each cell's triangles, upper first, restarted after each: more than 256 indices.
    memset(turn, 0, sizeof turn);
    uint16_t strip[4 * 2 * CELLS];
    for (int k = 0; k < 2 * CELLS; k++) {
        for (int j = 0; j < 3; j++) strip[4 * k + j] = (uint16_t)index_at(3 * k + j);
        strip[4 * k + 3] = 0xffff;
    }
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof strip, strip, GL_STATIC_DRAW);
    glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    for (int k = 0; k < 2; k++) {
        clear();
        glDrawElements(GL_TRIANGLE_STRIP, (GLsizei)(sizeof strip / 2), GL_UNSIGNED_SHORT, NULL);
        paint_list();
        check(__LINE__);
    }
    glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);

    // Vertices without indices, more each time (the lower triangle of a cell alone where the upper is drawn over it).
    for (int cells = 1; cells <= CELLS; cells *= 4) {
        clear();
        for (int c = CELLS - cells; c < CELLS; c++) paint(c, 1, (unsigned)(6 * c + 5));
        for (int c = CELLS - cells; c < CELLS; c++) paint(c, 0, (unsigned)(6 * c + 2));
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_ALWAYS);
        glDrawArrays(GL_TRIANGLES, 6 * (CELLS - cells), 6 * cells);
        // The overlap (the diagonal's pixels) goes to the lower triangles drawn again.
        for (int c = CELLS - cells; c < CELLS; c++) glDrawArrays(GL_TRIANGLES, 6 * c, 3);
        glDisable(GL_DEPTH_TEST);
        check(__LINE__);
    }

    glDeleteProgram(program);
    glDeleteBuffers(2, buffers);
    glDeleteVertexArrays(1, &array);
    NO_ERROR();
}

// Transform feedback of indexed draws (GL 3.3 core's; ES 3.0 refuses them): the captured order is the draw's, its pixels as
// when it is not captured.
static void captured(void) {
    const char *texts[2] = {core_vertex, core_fragment};
    const GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
    }
    const char *name = "v";
    glTransformFeedbackVaryings(program, 1, &name, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    glUseProgram(program);
    GLuint array = 0, buffers[3];
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenBuffers(3, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), NULL);
    glVertexAttribIPointer(1, 1, GL_UNSIGNED_INT, sizeof(Vertex), (const void *)8);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[2]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, VERTICES * 4, NULL, GL_STREAM_READ);
    for (int k = 0; k < 2 * CELLS; k++) turn[k] = (uint8_t)(k % 3);
    static uint32_t indices[VERTICES];
    fill(indices, 1);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices, GL_STATIC_DRAW);
    // Every other draw captured, of more indices than turned_small and then of fewer.
    for (int k = 0; k < 8; k++) {
        clear();
        if (k % 2) glBeginTransformFeedback(GL_TRIANGLES);
        const int n = k < 4 ? VERTICES : 60;
        for (int at = 0; at < VERTICES; at += n)
            glDrawElements(GL_TRIANGLES, VERTICES - at < n ? VERTICES - at : n, GL_UNSIGNED_INT, (const void *)(uintptr_t)(4 * at));
        if (k % 2) glEndTransformFeedback();
        paint_list();
        check(__LINE__);
        if (k % 2) {
            const uint32_t *got = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, VERTICES * 4, GL_MAP_READ_BIT);
            EXPECT(got != NULL);
            for (int i = 0; i < VERTICES; i++) EXPECT(got[i] == index_at(i));
            EXPECT(glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER));
        }
    }
    glDeleteProgram(program);
    glDeleteBuffers(3, buffers);
    glDeleteVertexArrays(1, &array);
    NO_ERROR();
}

static const char *block_vertex =
    "#version 300 es\n"
    "layout(location = 0) in vec4 position;\n"
    "void main() { gl_Position = position; }\n";
static const char *block_fragment =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(std140) uniform Block { vec4 tint; };\n"
    "out vec4 color;\n"
    "void main() { color = tint / 255.0; }\n";

// A quad over pixel rows [y0, y1) as a strip.
static void quad(float *to, int y0, int y1) {
    for (int k = 0; k < 4; k++) {
        to[4 * k] = k % 2 ? 1.0f : -1.0f;
        to[4 * k + 1] = (float)(k / 2 ? y1 : y0) / (H / 2) - 1;
        to[4 * k + 2] = 0;
        to[4 * k + 3] = 1;
    }
}
static void rows(int y0, int y1, uint32_t color) { for (int i = y0 * W; i < y1 * W; i++) expected[i] = color; }
static void tint(float *to, unsigned r) { to[0] = (float)r; to[1] = 10; to[2] = 20; to[3] = 255; }
static uint32_t tinted(unsigned r) { return r | (10u << 8) | (20u << 16) | (255u << 24); }

static void bindings(void) {
    const GLuint program = program_of(block_vertex, block_fragment);
    glUniformBlockBinding(program, glGetUniformBlockIndex(program, "Block"), 0);
    glUseProgram(program);
    GLuint array = 0, buffers[3];
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenBuffers(3, buffers);
    float data[16], block[4];
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    quad(data, 0, 4);
    glBufferData(GL_ARRAY_BUFFER, sizeof data, data, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    tint(block, 1);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, buffers[1]);
    glBufferData(GL_UNIFORM_BUFFER, sizeof block, block, GL_DYNAMIC_DRAW);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(0, 4, tinted(1));
    // The vertices alone written, then the block alone, by each call, the draws between reading what was written before.
    quad(data, 4, 8);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof data, data);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(4, 8, tinted(1));
    tint(block, 2);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof block, block);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(4, 8, tinted(2));
    quad(data, 8, 12);
    glBufferData(GL_ARRAY_BUFFER, sizeof data, data, GL_DYNAMIC_DRAW);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(8, 12, tinted(2));
    float *to = glMapBufferRange(GL_UNIFORM_BUFFER, 0, sizeof block, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
    EXPECT(to != NULL);
    tint(to, 3);
    // Drawing from a mapped block's buffer is refused.
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    EXPECT(glUnmapBuffer(GL_UNIFORM_BUFFER));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(8, 12, tinted(3));
    to = glMapBufferRange(GL_ARRAY_BUFFER, 0, sizeof data, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
    EXPECT(to != NULL);
    quad(to, 12, 16);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    EXPECT(glUnmapBuffer(GL_ARRAY_BUFFER));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(12, 16, tinted(3));
    // One buffer read as both: a quad, and at 256 the block. Another range, the same again, and a write of each part.
    uint8_t both[768] = {0};
    quad((float *)both, 16, 20);
    tint((float *)(both + 256), 4);
    tint((float *)(both + 512), 5);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[2]);
    glBufferData(GL_ARRAY_BUFFER, sizeof both, both, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glBindBufferRange(GL_UNIFORM_BUFFER, 0, buffers[2], 256, 16);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(16, 20, tinted(4));
    glBindBufferRange(GL_UNIFORM_BUFFER, 0, buffers[2], 512, 16);
    quad(data, 20, 24);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof data, data);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(20, 24, tinted(5));
    tint(block, 6);
    glBufferSubData(GL_UNIFORM_BUFFER, 512, sizeof block, block);
    quad(data, 24, 28);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof data, data);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(24, 28, tinted(6));
    // The program's block moved to another binding point and back.
    glBindBufferRange(GL_UNIFORM_BUFFER, 3, buffers[2], 256, 16);
    glUniformBlockBinding(program, 0, 3);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(24, 28, tinted(4));
    glUniformBlockBinding(program, 0, 0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); rows(24, 28, tinted(6));
    check(__LINE__);
    glDeleteProgram(program);
    glDeleteBuffers(3, buffers);
    glDeleteVertexArrays(1, &array);
    NO_ERROR();
}

static const char *texture_vertex =
    "#version 300 es\n"
    "void main() { gl_Position = vec4(gl_VertexID % 2 == 0 ? -1.0 : 1.0, gl_VertexID < 2 ? -1.0 : 1.0, 0.0, 1.0); }\n";
static const char *texture_fragment =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform sampler2D image;\n"
    "out vec4 color;\n"
    "void main() { color = texelFetch(image, ivec2(0), 0); }\n";

static void texel(uint32_t value) {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &value);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

// `other` deletes a texture and a buffer this context has bound, and makes their names' again: this context keeps the old
// ones until it binds the names again, though they are the names it has bound.
static void renamed(EGLContext context, EGLContext other) {
    const uint32_t before = tinted(40), after = tinted(80);
    const GLuint program = program_of(texture_vertex, texture_fragment);
    glUseProgram(program);
    const GLuint texture = 5000, buffer = 5001;        // names ES lets an application pick
    glBindTexture(GL_TEXTURE_2D, texture);
    texel(before);
    glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    glBufferData(GL_COPY_READ_BUFFER, 4, &before, GL_STATIC_DRAW);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    rows(0, H, before);
    check(__LINE__);
    EXPECT(eglMakeCurrent(display, surface, surface, other));
    glDeleteTextures(1, &texture);
    glDeleteBuffers(1, &buffer);
    glBindTexture(GL_TEXTURE_2D, texture);
    texel(after);
    const uint32_t longer[2] = {after, after};
    glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    glBufferData(GL_COPY_READ_BUFFER, 8, longer, GL_STATIC_DRAW);
    glFinish();
    NO_ERROR();
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    rows(0, H, before);
    check(__LINE__);
    GLint size = 0;
    glGetBufferParameteriv(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &size);
    EXPECT(size == 4);
    glBindTexture(GL_TEXTURE_2D, texture);
    glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    rows(0, H, after);
    check(__LINE__);
    glGetBufferParameteriv(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &size);
    EXPECT(size == 8);
    glDeleteTextures(1, &texture);
    glDeleteBuffers(1, &buffer);
    glDeleteProgram(program);
    NO_ERROR();
}

// The loader's thread: round after round, a texture of W by H texels, a quad's buffer and a program, all of the round's own
// colors; the drawer takes a round's names once its fence is set, and gives the slot back.
#define ROUNDS 24
typedef struct { GLuint texture, buffer, program; GLsync fence; atomic_int ready; } Load;
static Load loads[2];
static uint32_t texel_of(int round, int x, int y) {
    return (uint32_t)((x * 7 + round * 13) & 255) | ((uint32_t)((y * 5 + round * 3) & 255) << 8) | ((uint32_t)(round * 9 & 255) << 16) | (255u << 24);
}
static const char *loaded_vertex =
    "#version 300 es\n"
    "layout(location = 0) in vec4 position;\n"
    "void main() { gl_Position = position; }\n";

static void load(Load *to, int round) {
    static uint8_t rgb[H][W * 3 + 4];              // rows W * 3 bytes, padded to a multiple of 4 and 4 more (a row length of W + 1)
    memset(rgb, 0, sizeof rgb);
    const size_t stride = ((W + 1) * 3 + 3) / 4 * 4;
    EXPECT(stride <= sizeof rgb[0]);
    uint8_t *bytes = (uint8_t *)rgb;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const uint32_t v = texel_of(round, x, y);
            for (int k = 0; k < 3; k++) bytes[(size_t)y * stride + (size_t)(3 * x + k)] = (uint8_t)(v >> (8 * k));
        }
    glPixelStorei(GL_UNPACK_ROW_LENGTH, W + 1);
    GLuint unpack = 0;
    if (round % 2) {
        glGenBuffers(1, &unpack);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, sizeof rgb, rgb, GL_STREAM_DRAW);
        bytes = NULL;
    }
    glGenTextures(1, &to->texture);
    glBindTexture(GL_TEXTURE_2D, to->texture);
    if (round % 4 < 2) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, W, H, 0, GL_RGB, GL_UNSIGNED_BYTE, bytes);
    else {
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGB8, W, H);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H / 2, GL_RGB, GL_UNSIGNED_BYTE, bytes);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, H / 2, W, H / 2, GL_RGB, GL_UNSIGNED_BYTE, (uint8_t *)((uintptr_t)bytes + stride * (H / 2)));
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glDeleteBuffers(1, &unpack);
    // The quad at the end of 64 KiB, written whole and then in part.
    static float vertices_of[16384];
    memset(vertices_of, 0, sizeof vertices_of);
    glGenBuffers(1, &to->buffer);
    glBindBuffer(GL_ARRAY_BUFFER, to->buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof vertices_of, vertices_of, GL_STATIC_DRAW);
    quad(vertices_of + 16384 - 16, 0, H);
    glBufferSubData(GL_ARRAY_BUFFER, 32768, 32768, vertices_of + 8192);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    char text[512];
    snprintf(text, sizeof text, "#version 300 es\nprecision highp float;\nuniform sampler2D image;\nout vec4 color;\n"
        "void main() { color = texelFetch(image, ivec2(gl_FragCoord.xy), 0); color.a = %d.0 / 255.0; }\n", 100 + round);
    to->program = program_of(loaded_vertex, text);
    to->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();
    NO_ERROR();
}

static void *loader(void *context) {
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, (EGLContext)context));
    for (int round = 0; round < ROUNDS; round++) {
        Load *to = &loads[round % 2];
        while (atomic_load(&to->ready)) {}
        load(to, round);
        atomic_store(&to->ready, 1);
    }
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    return NULL;
}

static void loaded(EGLContext other) {
    const GLuint program = program_of(block_vertex, block_fragment);
    glUniformBlockBinding(program, glGetUniformBlockIndex(program, "Block"), 0);
    GLuint array = 0, buffers[2];
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glEnableVertexAttribArray(0);
    glGenBuffers(2, buffers);
    float data[16], block[4];
    pthread_t thread;
    EXPECT(pthread_create(&thread, NULL, loader, other) == 0);
    for (int round = 0; round < ROUNDS; round++) {
        Load *from = &loads[round % 2];
        // This context's own draws, its buffers rewritten, until the round is loaded.
        int frame = 0;
        do {
            clear();
            glUseProgram(program);
            glBindBufferBase(GL_UNIFORM_BUFFER, 0, buffers[1]);
            for (int k = 0; k < H / 4; k++) {
                quad(data, 4 * k, 4 * k + 4);
                glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
                glBufferData(GL_ARRAY_BUFFER, sizeof data, data, GL_STREAM_DRAW);
                glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
                tint(block, (unsigned)(frame + k) & 255);
                glBufferData(GL_UNIFORM_BUFFER, sizeof block, block, GL_STREAM_DRAW);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                rows(4 * k, 4 * k + 4, tinted((unsigned)(frame + k) & 255));
            }
            check(__LINE__);
            frame++;
        } while (!atomic_load(&from->ready));
        glWaitSync(from->fence, 0, GL_TIMEOUT_IGNORED);
        glDeleteSync(from->fence);
        clear();
        glUseProgram(from->program);
        glBindTexture(GL_TEXTURE_2D, from->texture);
        glBindBuffer(GL_ARRAY_BUFFER, from->buffer);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, (const void *)(uintptr_t)(65536 - 64));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) expected[y * W + x] = (texel_of(round, x, y) & 0xffffff) | ((uint32_t)(100 + round) << 24);
        check(__LINE__);
        glDeleteTextures(1, &from->texture);
        glDeleteBuffers(1, &from->buffer);
        glDeleteProgram(from->program);
        atomic_store(&from->ready, 0);
    }
    EXPECT(pthread_join(thread, NULL) == 0);
    glDeleteProgram(program);
    glDeleteBuffers(2, buffers);
    glDeleteVertexArrays(1, &array);
    NO_ERROR();
}

int main(void) {
    const char *target = getenv("TEZHIP_GL_TARGET");
    metal = target == NULL || strcmp(target, "vulkan") != 0;
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR | EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    surface = eglCreatePbufferSurface(display, config, size);
    const EGLint es3[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3), other = eglCreateContext(display, config, context, es3);
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && other != EGL_NO_CONTEXT);
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    glViewport(0, 0, W, H);
    make_vertices();
    turned();
    bindings();
    renamed(context, other);
    loaded(other);
    if (metal) {
        EXPECT(eglBindAPI(EGL_OPENGL_API));
        const EGLint core[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
        EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core);
        EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
        glViewport(0, 0, W, H);
        captured();
    }
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_kept: ok");
    return 0;
}
