// Tezhip's vertex arrays and draws of ES 3.0 and GL 3.3 core, in ES 3.0 and GL 3.3 core contexts,
// every pixel checked against an image computed here. Each draw fills cells of 4 by 4 pixels:
// - ES 3.0: vertex array objects keeping their arrays and element buffers apart; integer arrays of bytes, shorts and
//   32-bit integers (3-component bytes converted) and integer current values; instanced draws with divisors 1 and 2 and
//   gl_InstanceID, from buffers and from client memory (the per-vertex arrays rebased, the per-instance ones not);
//   glDrawRangeElements with 32-bit indices; primitive restart at the fixed index in strips of 16-, 32- and 8-bit
//   indices, a list dropping its unfinished triangle, and a fan; half floats (3-component ones converted) and the
//   packed 2_10_10_10 types, normalized and not; gl_VertexID with client arrays drawn from a first vertex and from
//   indices; the queries and errors;
// - GL 3.3 core: base-vertex draws (negative too), multi-draws, glPrimitiveRestartIndex's index in 16- and 32-bit strips,
//   GL_BGRA and GL_DOUBLE arrays, and the profile's errors;
// - ES 2.0: ES 3.0's commands and enums refused.
#define EGL_EGLEXT_PROTOTYPES 1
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
#define H 48

// Desktop GL's (GL/glcorearb.h's; this test includes ES 3.0's header alone).
#define GL_BGRA_ 0x80E1
#define GL_DOUBLE_ 0x140A
#define GL_PRIMITIVE_RESTART_ 0x8F9D
typedef void (*DrawElementsBaseVertex)(GLenum, GLsizei, GLenum, const void *, GLint);
typedef void (*DrawRangeElementsBaseVertex)(GLenum, GLuint, GLuint, GLsizei, GLenum, const void *, GLint);
typedef void (*DrawElementsInstancedBaseVertex)(GLenum, GLsizei, GLenum, const void *, GLsizei, GLint);
typedef void (*MultiDrawArrays)(GLenum, const GLint *, const GLsizei *, GLsizei);
typedef void (*MultiDrawElementsBaseVertex)(GLenum, const GLsizei *, GLenum, const void *const *, GLsizei, const GLint *);
typedef void (*PrimitiveRestartIndex)(GLuint);

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

// The image the draws since the last clear should make: cells filled over the clear color (0).
static uint32_t expected[W * H];

static void clear(void) {
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    memset(expected, 0, sizeof expected);
}

static void cell(int i, int j, uint32_t color) {
    for (int y = 4 * j; y < 4 * j + 4; y++)
        for (int x = 4 * i; x < 4 * i + 4; x++) expected[y * W + x] = color;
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
    if (!linked) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    return program;
}

static GLuint buffer_of(GLenum target, const void *data, GLsizeiptr size) {
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(target, buffer);
    glBufferData(target, size, data, GL_STATIC_DRAW);
    return buffer;
}

// Cell (i, j)'s corners in pixels, as a strip: (x0, y0), (x1, y0), (x0, y1), (x1, y1).
static void quad_shorts(int16_t *out, int i, int j) {
    int16_t x0 = (int16_t)(4 * i), y0 = (int16_t)(4 * j);
    int16_t v[8] = {x0, y0, (int16_t)(x0 + 4), y0, x0, (int16_t)(y0 + 4), (int16_t)(x0 + 4), (int16_t)(y0 + 4)};
    memcpy(out, v, sizeof v);
}

static void quad_floats(float *out, int i, int j) {
    int16_t v[8];
    quad_shorts(v, i, j);
    for (int k = 0; k < 8; k++) out[k] = v[k];
}

// Integers: corners, a color, a signed change to it, and a 32-bit check (magenta when it reads wrong).
static const char *integer_vertex =
    "#version 300 es\n"
    "layout(location = 0) in ivec2 corner;\n"
    "layout(location = 1) in uvec4 value;\n"
    "layout(location = 2) in ivec3 delta;\n"
    "layout(location = 3) in uint big;\n"
    "flat out uvec4 v;\n"
    "void main() {\n"
    "    v = uvec4(ivec4(value) + ivec4(delta, 0));\n"
    "    if (big != 4294967280u) v = uvec4(255u, 0u, 255u, 255u);\n"
    "    gl_Position = vec4(float(corner.x) / 16.0 - 1.0, float(corner.y) / 24.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
static const char *integer_fragment =
    "#version 300 es\n"
    "precision mediump float;\n"
    "flat in uvec4 v;\n"
    "out vec4 color;\n"
    "void main() { color = vec4(v) / 255.0; }\n";

// Instances: a cell's corners placed by a per-instance offset, colored per instance pair, blue counting instances.
static const char *instance_vertex =
    "#version 300 es\n"
    "layout(location = 0) in ivec2 corner;\n"
    "layout(location = 1) in ivec2 offset;\n"
    "layout(location = 2) in uvec4 value;\n"
    "flat out uvec4 v;\n"
    "void main() {\n"
    "    v = value + uvec4(0u, 0u, uint(gl_InstanceID) * 10u, 0u);\n"
    "    ivec2 p = corner + offset;\n"
    "    gl_Position = vec4(float(p.x) / 16.0 - 1.0, float(p.y) / 24.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

// Floats: corners and a color, scaled.
static const char *float_vertex =
    "#version 300 es\n"
    "layout(location = 0) in vec2 corner;\n"
    "layout(location = 1) in vec4 tone;\n"
    "uniform vec4 scale;\n"
    "flat out vec4 v;\n"
    "void main() { v = tone * scale; gl_Position = vec4(corner.x / 16.0 - 1.0, corner.y / 24.0 - 1.0, 0.0, 1.0); }\n";
static const char *float_fragment =
    "#version 300 es\n"
    "precision mediump float;\n"
    "flat in vec4 v;\n"
    "out vec4 color;\n"
    "void main() { color = v; }\n";
static const char *core_vertex =
    "#version 330 core\n"
    "layout(location = 0) in vec2 corner;\n"
    "layout(location = 1) in vec4 tone;\n"
    "flat out vec4 v;\n"
    "void main() { v = tone; gl_Position = vec4(corner.x / 16.0 - 1.0, corner.y / 24.0 - 1.0, 0.0, 1.0); }\n";
static const char *core_fragment =
    "#version 330 core\n"
    "flat in vec4 v;\n"
    "out vec4 color;\n"
    "void main() { color = v; }\n";

static void es3_integers(void) {
    GLuint program = program_of(integer_vertex, integer_fragment);
    glUseProgram(program);
    GLuint arrays[3];
    glGenVertexArrays(3, arrays);
    EXPECT(!glIsVertexArray(arrays[0]));
    glBindVertexArray(arrays[0]);
    EXPECT(glIsVertexArray(arrays[0]));
    GLint value = 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &value); EXPECT(value == (GLint)arrays[0]);

    // Object A: cells (0, 0) and (1, 0) from integer arrays and 16-bit indices.
    int16_t corners[16];
    quad_shorts(corners, 0, 0);
    quad_shorts(corners + 8, 1, 0);
    buffer_of(GL_ARRAY_BUFFER, corners, sizeof corners);
    glVertexAttribIPointer(0, 2, GL_SHORT, 0, NULL);
    glEnableVertexAttribArray(0);
    uint8_t colors[32];
    int8_t deltas[24];
    for (int v = 0; v < 8; v++) {
        const uint8_t c[4] = {100, 150, 200, 255}, d[4] = {10, 20, 30, 255};
        const int8_t e[3] = {-50, 10, -100}, f[3] = {5, 5, 5};
        memcpy(colors + 4 * v, v < 4 ? c : d, 4);
        memcpy(deltas + 3 * v, v < 4 ? e : f, 3);
    }
    buffer_of(GL_ARRAY_BUFFER, colors, sizeof colors);
    glVertexAttribIPointer(1, 4, GL_UNSIGNED_BYTE, 0, NULL);
    glEnableVertexAttribArray(1);
    buffer_of(GL_ARRAY_BUFFER, deltas, sizeof deltas);
    glVertexAttribIPointer(2, 3, GL_BYTE, 0, NULL);
    glEnableVertexAttribArray(2);
    uint32_t bigs[8];
    for (int v = 0; v < 8; v++) bigs[v] = 0xFFFFFFF0u;
    buffer_of(GL_ARRAY_BUFFER, bigs, sizeof bigs);
    glVertexAttribIPointer(3, 1, GL_UNSIGNED_INT, 0, NULL);
    glEnableVertexAttribArray(3);
    const uint16_t list[12] = {0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7};
    GLuint elements_a = buffer_of(GL_ELEMENT_ARRAY_BUFFER, list, sizeof list);
    glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &value); EXPECT(value == 1);
    glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_SIZE, &value); EXPECT(value == 3);
    NO_ERROR();

    // Object B: cells (2, 0) and (3, 0), its colors the current values (integers), 32-bit indices.
    glBindVertexArray(arrays[1]);
    glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &value); EXPECT(value == 0);
    int16_t more[16];
    quad_shorts(more, 2, 0);
    quad_shorts(more + 8, 3, 0);
    buffer_of(GL_ARRAY_BUFFER, more, sizeof more);
    glVertexAttribIPointer(0, 2, GL_SHORT, 0, NULL);
    glEnableVertexAttribArray(0);
    glVertexAttribI4ui(1, 7, 77, 177, 255);
    glVertexAttribI4i(2, -7, 0, 3, 0);
    glVertexAttribI4ui(3, 0xFFFFFFF0u, 0, 0, 1);
    const uint32_t wide[12] = {0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7};
    GLuint elements_b = buffer_of(GL_ELEMENT_ARRAY_BUFFER, wide, sizeof wide);
    // A client array is ES's default object's alone.
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribIPointer(1, 4, GL_UNSIGNED_BYTE, 0, colors);
    EXPECT(glGetError() == GL_INVALID_OPERATION);

    clear();
    glBindVertexArray(arrays[0]);
    glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &value); EXPECT(value == (GLint)elements_a);
    glDrawElements(GL_TRIANGLES, 12, GL_UNSIGNED_SHORT, NULL);
    glBindVertexArray(arrays[1]);
    glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &value); EXPECT(value == (GLint)elements_b);
    glDrawElements(GL_TRIANGLES, 12, GL_UNSIGNED_INT, NULL);
    cell(0, 0, rgba(50, 160, 100, 255));
    cell(1, 0, rgba(15, 25, 35, 255));
    cell(2, 0, rgba(0, 77, 180, 255));
    cell(3, 0, rgba(0, 77, 180, 255));
    check(__LINE__);

    GLuint ints[4];
    glGetVertexAttribIuiv(1, GL_CURRENT_VERTEX_ATTRIB, ints); EXPECT(ints[0] == 7 && ints[1] == 77 && ints[2] == 177 && ints[3] == 255);
    GLint signed_ints[4];
    glGetVertexAttribIiv(2, GL_CURRENT_VERTEX_ATTRIB, signed_ints);
    EXPECT(signed_ints[0] == -7 && signed_ints[1] == 0 && signed_ints[2] == 3 && signed_ints[3] == 0);
    // Names: one never generated is refused; deleting the bound object binds the default one.
    glBindVertexArray(12345);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glDeleteVertexArrays(1, &arrays[1]);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &value); EXPECT(value == 0);
    EXPECT(!glIsVertexArray(arrays[1]) && !glIsVertexArray(arrays[2]));
    glDeleteVertexArrays(2, &arrays[1]);
    GLint64 most = 0;
    glGetInteger64v(GL_MAX_ELEMENT_INDEX, &most); EXPECT(most == 0xFFFFFFFFll);
    glGetIntegerv(GL_MAX_ELEMENT_INDEX, &value); EXPECT(value == 0x7FFFFFFF);
    NO_ERROR();
    glBindVertexArray(arrays[0]);
    glDeleteVertexArrays(1, &arrays[0]);
    NO_ERROR();
}

static void es3_instances(void) {
    GLuint program = program_of(instance_vertex, integer_fragment);
    glUseProgram(program);
    GLuint vertex_array = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    int16_t corners[8];
    quad_shorts(corners, 0, 0);
    buffer_of(GL_ARRAY_BUFFER, corners, sizeof corners);
    glVertexAttribIPointer(0, 2, GL_SHORT, 0, NULL);
    glEnableVertexAttribArray(0);
    // Five instances in row 2, a color for each pair.
    int16_t offsets[10];
    for (int k = 0; k < 5; k++) { offsets[2 * k] = (int16_t)(4 * k); offsets[2 * k + 1] = 8; }
    buffer_of(GL_ARRAY_BUFFER, offsets, sizeof offsets);
    glVertexAttribIPointer(1, 2, GL_SHORT, 0, NULL);
    glEnableVertexAttribArray(1);
    glVertexAttribDivisor(1, 1);
    const uint8_t colors[12] = {200, 0, 0, 255, 0, 200, 0, 255, 0, 0, 100, 255};
    buffer_of(GL_ARRAY_BUFFER, colors, sizeof colors);
    glVertexAttribIPointer(2, 4, GL_UNSIGNED_BYTE, 0, NULL);
    glEnableVertexAttribArray(2);
    glVertexAttribDivisor(2, 2);
    GLint value = 0;
    glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &value); EXPECT(value == 2);
    clear();
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 5);
    uint32_t row[5];
    for (int k = 0; k < 5; k++) {
        const uint8_t *c = colors + 4 * (k / 2);
        row[k] = rgba(c[0], c[1], c[2] + 10u * (unsigned)k, c[3]);
        cell(k, 2, row[k]);
    }
    check(__LINE__);
    // The same from 16-bit indices in a buffer.
    const uint16_t list[6] = {0, 1, 2, 2, 1, 3};
    buffer_of(GL_ELEMENT_ARRAY_BUFFER, list, sizeof list);
    clear();
    glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL, 5);
    for (int k = 0; k < 5; k++) cell(k, 2, row[k]);
    check(__LINE__);
    // Client memory in the default object: the corners from vertex 4 (the first four far off), three instances in row 3
    // from client indices, then in row 4 from a first vertex of 4.
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    int16_t client_corners[16];
    for (int k = 0; k < 8; k++) client_corners[k] = 3000;
    quad_shorts(client_corners + 8, 0, 0);
    glVertexAttribIPointer(0, 2, GL_SHORT, 0, client_corners);
    glEnableVertexAttribArray(0);
    int16_t client_offsets[6] = {0, 12, 4, 12, 8, 12};
    glVertexAttribIPointer(1, 2, GL_SHORT, 0, client_offsets);
    glEnableVertexAttribArray(1);
    glVertexAttribDivisor(1, 1);
    const uint8_t client_colors[12] = {10, 20, 30, 255, 40, 50, 60, 255, 70, 80, 90, 255};
    glVertexAttribIPointer(2, 4, GL_UNSIGNED_BYTE, 0, client_colors);
    glEnableVertexAttribArray(2);
    glVertexAttribDivisor(2, 1);
    const uint16_t strip[4] = {4, 5, 6, 7};
    clear();
    glDrawElementsInstanced(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, strip, 3);
    for (int k = 0; k < 3; k++) cell(k, 3, rgba(10 + 30u * (unsigned)k, 20 + 30u * (unsigned)k, 30 + 30u * (unsigned)k + 10u * (unsigned)k, 255));
    for (int k = 0; k < 3; k++) client_offsets[2 * k + 1] = 16;
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 4, 4, 3);
    for (int k = 0; k < 3; k++) cell(k, 4, rgba(10 + 30u * (unsigned)k, 20 + 30u * (unsigned)k, 30 + 30u * (unsigned)k + 10u * (unsigned)k, 255));
    check(__LINE__);
    for (int k = 0; k < 3; k++) { glVertexAttribDivisor((GLuint)k, 0); glDisableVertexAttribArray((GLuint)k); }
    glDeleteVertexArrays(1, &vertex_array);
    NO_ERROR();
}

// Float arrays: cell (i, j)'s quad at `first` of `corners` (16 vertices a row of four cells, rows `j`).
static GLuint float_program(void) {
    GLuint program = program_of(float_vertex, float_fragment);
    glUseProgram(program);
    glUniform4f(glGetUniformLocation(program, "scale"), 1, 1, 1, 1);
    return program;
}

static void es3_restart(void) {
    float_program();
    GLuint vertex_array = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    // Vertices 0-15 row 6, 16-31 row 7, 32-39 row 8 (cells 0 to 3, then 0 and 1), each cell a color of its own.
    float corners[40 * 2];
    uint8_t tones[40 * 4];
    uint32_t color_of[10];
    for (int q = 0; q < 10; q++) {
        int i = q < 8 ? q % 4 : q - 8, j = q < 4 ? 6 : q < 8 ? 7 : 8;
        quad_floats(corners + 8 * q, i, j);
        color_of[q] = rgba(20u * (unsigned)q + 15, 250 - 20u * (unsigned)q, (unsigned)(q * 37) % 256, 255);
        for (int v = 0; v < 4; v++) memcpy(tones + 16 * q + 4 * v, &color_of[q], 4);
    }
    buffer_of(GL_ARRAY_BUFFER, corners, sizeof corners);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    buffer_of(GL_ARRAY_BUFFER, tones, sizeof tones);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, NULL);
    glEnableVertexAttribArray(1);
    glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    EXPECT(glIsEnabled(GL_PRIMITIVE_RESTART_FIXED_INDEX));
    clear();
    // 16-bit and 32-bit strips from buffers (the targets' own restart), an 8-bit strip and a fan (rewritten), and a list
    // whose unfinished triangle before its restart is dropped.
    const uint16_t strip16[9] = {0, 1, 2, 3, 0xFFFF, 4, 5, 6, 7};
    buffer_of(GL_ELEMENT_ARRAY_BUFFER, strip16, sizeof strip16);
    glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_SHORT, NULL);
    const uint32_t strip32[9] = {8, 9, 10, 11, 0xFFFFFFFFu, 12, 13, 14, 15};
    buffer_of(GL_ELEMENT_ARRAY_BUFFER, strip32, sizeof strip32);
    glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_INT, NULL);
    const uint8_t strip8[9] = {16, 17, 18, 19, 0xFF, 20, 21, 22, 23};
    buffer_of(GL_ELEMENT_ARRAY_BUFFER, strip8, sizeof strip8);
    glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_BYTE, NULL);
    const uint16_t list[15] = {24, 25, 26, 26, 25, 27, 28, 29, 0xFFFF, 28, 29, 30, 30, 29, 31};
    buffer_of(GL_ELEMENT_ARRAY_BUFFER, list, sizeof list);
    glDrawElements(GL_TRIANGLES, 15, GL_UNSIGNED_SHORT, NULL);
    const uint16_t fan[9] = {32, 33, 35, 34, 0xFFFF, 36, 37, 39, 38};
    buffer_of(GL_ELEMENT_ARRAY_BUFFER, fan, sizeof fan);
    glDrawElements(GL_TRIANGLE_FAN, 9, GL_UNSIGNED_SHORT, NULL);
    for (int q = 0; q < 10; q++) cell(q < 8 ? q % 4 : q - 8, q < 4 ? 6 : q < 8 ? 7 : 8, color_of[q]);
    check(__LINE__);
    // glDrawRangeElements, 32-bit indices: cells (0, 6) and (1, 6) again, restart off.
    glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    const uint32_t pair[12] = {0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7};
    buffer_of(GL_ELEMENT_ARRAY_BUFFER, pair, sizeof pair);
    clear();
    glDrawRangeElements(GL_TRIANGLES, 0, 7, 12, GL_UNSIGNED_INT, NULL);
    cell(0, 6, color_of[0]);
    cell(1, 6, color_of[1]);
    check(__LINE__);
    glDrawRangeElements(GL_TRIANGLES, 7, 0, 12, GL_UNSIGNED_INT, NULL);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glDeleteVertexArrays(1, &vertex_array);
    NO_ERROR();
}

// Half floats and the packed types, each a cell of row 9.
static void es3_formats(void) {
    GLuint program = float_program();
    GLint scale = glGetUniformLocation(program, "scale");
    GLuint vertex_array = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    // Corners as half floats (small integers are exact).
    uint16_t halves[32];
    for (int q = 0; q < 4; q++) {
        float f[8];
        quad_floats(f, q, 9);
        for (int k = 0; k < 8; k++) {
            // Small integers' half floats: exponent from the highest bit, mantissa the rest.
            unsigned n = (unsigned)f[k], e = 0;
            if (n == 0) { halves[8 * q + k] = 0; continue; }
            while ((n >> (e + 1)) != 0) e++;
            halves[8 * q + k] = (uint16_t)(((e + 15) << 10) | ((n << (10 - e)) & 0x3FF));
        }
    }
    buffer_of(GL_ARRAY_BUFFER, halves, sizeof halves);
    glVertexAttribPointer(0, 2, GL_HALF_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    clear();
    // Normalized unsigned 2_10_10_10 (fetched as it is): (1023, 341, 682, 3).
    // Each array holds 16 vertices, a cell's draw reading its four.
    uint32_t packed[16];
    for (int v = 0; v < 16; v++) packed[v] = 1023u | (341u << 10) | (682u << 20) | (3u << 30);
    GLuint tones = buffer_of(GL_ARRAY_BUFFER, packed, sizeof packed);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_INT_2_10_10_10_REV, GL_TRUE, 0, NULL);
    glEnableVertexAttribArray(1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    cell(0, 9, rgba(255, 85, 170, 255));
    // Normalized signed (converted): (511, 170, -511, 1) reads (1, 170 / 511, -1, 1).
    for (int v = 0; v < 16; v++) packed[v] = 511u | (170u << 10) | ((1024u - 511u) << 20) | (1u << 30);
    glBufferData(GL_ARRAY_BUFFER, sizeof packed, packed, GL_STATIC_DRAW);
    glVertexAttribPointer(1, 4, GL_INT_2_10_10_10_REV, GL_TRUE, 0, NULL);
    glDrawArrays(GL_TRIANGLE_STRIP, 4, 4);
    cell(1, 9, rgba(255, 85, 0, 255));
    // Three half floats (converted): (0.75, 0.25, 1.0), w 1.
    uint16_t three[48];
    for (int v = 0; v < 16; v++) { three[3 * v] = 0x3A00; three[3 * v + 1] = 0x3400; three[3 * v + 2] = 0x3C00; }
    buffer_of(GL_ARRAY_BUFFER, three, sizeof three);
    glVertexAttribPointer(1, 3, GL_HALF_FLOAT, GL_FALSE, 0, NULL);
    glDrawArrays(GL_TRIANGLE_STRIP, 8, 4);
    cell(2, 9, rgba(191, 64, 255, 255));
    // Unsigned 2_10_10_10 as integers (converted), scaled back: (1023, 0, 341, 3).
    for (int v = 0; v < 16; v++) packed[v] = 1023u | (0u << 10) | (341u << 20) | (3u << 30);
    glBindBuffer(GL_ARRAY_BUFFER, tones);
    glBufferData(GL_ARRAY_BUFFER, sizeof packed, packed, GL_STATIC_DRAW);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_INT_2_10_10_10_REV, GL_FALSE, 0, NULL);
    glUniform4f(scale, 1.0f / 1023, 1.0f / 1023, 1.0f / 1023, 1.0f / 3);
    glDrawArrays(GL_TRIANGLE_STRIP, 12, 4);
    cell(3, 9, rgba(255, 0, 85, 255));
    check(__LINE__);
    // The packed types take four components.
    glVertexAttribPointer(1, 3, GL_INT_2_10_10_10_REV, GL_TRUE, 0, NULL);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glVertexAttribPointer(1, 4, GL_BGRA_, GL_FALSE, 0, NULL);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glDeleteVertexArrays(1, &vertex_array);
    NO_ERROR();
}

// gl_VertexID with client arrays (which are not rebased for it): each quad placed by its vertices' numbers in row 10.
static const char *vertex_id_vertex =
    "#version 300 es\n"
    "layout(location = 0) in vec4 tone;\n"
    "flat out vec4 v;\n"
    "void main() {\n"
    "    int quad = gl_VertexID / 4, corner = gl_VertexID % 4;\n"
    "    vec2 p = vec2(float(4 * quad + 4 * (corner % 2)), float(40 + 4 * (corner / 2)));\n"
    "    v = tone;\n"
    "    gl_Position = vec4(p.x / 16.0 - 1.0, p.y / 24.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static void es3_vertex_id(void) {
    GLuint program = program_of(vertex_id_vertex, float_fragment);
    glUseProgram(program);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    uint8_t tones[12 * 4];
    for (int v = 0; v < 12; v++) {
        const uint8_t c[4] = {(uint8_t)(40 * (v / 4) + 30), (uint8_t)(200 - 50 * (v / 4)), 77, 255};
        memcpy(tones + 4 * v, c, 4);
    }
    glVertexAttribPointer(0, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, tones);
    glEnableVertexAttribArray(0);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 4, 4);
    const uint16_t strip[4] = {8, 9, 10, 11};
    glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, strip);
    cell(1, 10, rgba(70, 150, 77, 255));
    cell(2, 10, rgba(110, 100, 77, 255));
    check(__LINE__);
    glDisableVertexAttribArray(0);
    NO_ERROR();
}

static void core33(void) {
    DrawElementsBaseVertex draw_base = (DrawElementsBaseVertex)eglGetProcAddress("glDrawElementsBaseVertex");
    DrawRangeElementsBaseVertex draw_range_base = (DrawRangeElementsBaseVertex)eglGetProcAddress("glDrawRangeElementsBaseVertex");
    DrawElementsInstancedBaseVertex draw_instanced_base = (DrawElementsInstancedBaseVertex)eglGetProcAddress("glDrawElementsInstancedBaseVertex");
    MultiDrawArrays multi_arrays = (MultiDrawArrays)eglGetProcAddress("glMultiDrawArrays");
    MultiDrawElementsBaseVertex multi_elements = (MultiDrawElementsBaseVertex)eglGetProcAddress("glMultiDrawElementsBaseVertex");
    PrimitiveRestartIndex restart_index = (PrimitiveRestartIndex)eglGetProcAddress("glPrimitiveRestartIndex");
    EXPECT(draw_base && draw_range_base && draw_instanced_base && multi_arrays && multi_elements && restart_index);
    GLuint program = program_of(core_vertex, core_fragment);
    glUseProgram(program);
    GLuint vertex_array = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    // Vertices 0-15 row 0, 16-31 row 1, 32-47 row 2, each cell a color.
    float corners[48 * 2];
    uint8_t tones[48 * 4];
    uint32_t color_of[12];
    for (int q = 0; q < 12; q++) {
        quad_floats(corners + 8 * q, q % 4, q / 4);
        color_of[q] = rgba(255 - 20u * (unsigned)q, 10u + 20u * (unsigned)q, (unsigned)(q * 53) % 256, 255);
        for (int v = 0; v < 4; v++) memcpy(tones + 16 * q + 4 * v, &color_of[q], 4);
    }
    buffer_of(GL_ARRAY_BUFFER, corners, sizeof corners);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    buffer_of(GL_ARRAY_BUFFER, tones, sizeof tones);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, NULL);
    glEnableVertexAttribArray(1);
    const uint16_t strips[8] = {0, 1, 2, 3, 8, 9, 10, 11};
    buffer_of(GL_ELEMENT_ARRAY_BUFFER, strips, sizeof strips);
    clear();
    // Base vertices: cells 1, 3, 0 (from indices 8 to 11 less 8) and 2.
    draw_base(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, NULL, 4);
    draw_base(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, (const void *)8, 4);
    draw_range_base(GL_TRIANGLE_STRIP, 0, 3, 4, GL_UNSIGNED_SHORT, (const void *)8, -8);
    draw_instanced_base(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, NULL, 1, 8);
    // Multi-draws: row 1's cells 0 and 1 from arrays, 2 and 3 from indices with base vertices.
    const GLint firsts[2] = {16, 20};
    const GLsizei counts[2] = {4, 4};
    multi_arrays(GL_TRIANGLE_STRIP, firsts, counts, 2);
    const void *offsets[2] = {NULL, NULL};
    const GLint bases[2] = {24, 28};
    multi_elements(GL_TRIANGLE_STRIP, counts, GL_UNSIGNED_SHORT, offsets, 2, bases);
    for (int q = 0; q < 8; q++) cell(q % 4, q / 4, color_of[q]);
    check(__LINE__);
    // glPrimitiveRestartIndex's: 1000 in a 16-bit strip, 0xFFFF in a 32-bit one (rewritten to the targets' own).
    restart_index(1000);
    glEnable(GL_PRIMITIVE_RESTART_);
    GLint value = 0;
    glGetIntegerv(0x8F9E, &value); EXPECT(value == 1000);
    const uint16_t strip16[9] = {32, 33, 34, 35, 1000, 36, 37, 38, 39};
    buffer_of(GL_ELEMENT_ARRAY_BUFFER, strip16, sizeof strip16);
    clear();
    glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_SHORT, NULL);
    restart_index(0xFFFF);
    const uint32_t strip32[9] = {40, 41, 42, 43, 0xFFFF, 44, 45, 46, 47};
    buffer_of(GL_ELEMENT_ARRAY_BUFFER, strip32, sizeof strip32);
    glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_INT, NULL);
    for (int q = 8; q < 12; q++) cell(q % 4, q / 4, color_of[q]);
    check(__LINE__);
    glDisable(GL_PRIMITIVE_RESTART_);
    // GL_BGRA bytes and GL_DOUBLE corners: cell (0, 3).
    double doubles[8];
    float f[8];
    quad_floats(f, 0, 3);
    for (int k = 0; k < 8; k++) doubles[k] = f[k];
    buffer_of(GL_ARRAY_BUFFER, doubles, sizeof doubles);
    glVertexAttribPointer(0, 2, GL_DOUBLE_, GL_FALSE, 0, NULL);
    const uint8_t bgra[16] = {30, 60, 90, 255, 30, 60, 90, 255, 30, 60, 90, 255, 30, 60, 90, 255};
    buffer_of(GL_ARRAY_BUFFER, bgra, sizeof bgra);
    glVertexAttribPointer(1, GL_BGRA_, GL_UNSIGNED_BYTE, GL_TRUE, 0, NULL);
    glGetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_SIZE, &value); EXPECT(value == GL_BGRA_);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    cell(0, 3, rgba(90, 60, 30, 255));
    check(__LINE__);
    // Core's errors: client arrays, GL_FIXED, GL_BGRA of floats or unnormalized; ES 3.0's fixed restart.
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, bgra);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glBindBuffer(GL_ARRAY_BUFFER, 1);
    glVertexAttribPointer(1, 4, GL_FIXED, GL_FALSE, 0, NULL);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glVertexAttribPointer(1, GL_BGRA_, GL_FLOAT, GL_TRUE, 0, NULL);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glVertexAttribPointer(1, GL_BGRA_, GL_UNSIGNED_BYTE, GL_FALSE, 0, NULL);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glDeleteVertexArrays(1, &vertex_array);
    NO_ERROR();
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR | EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);

    // ES 2.0 refuses ES 3.0's commands and enums.
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext old = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(old != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, old));
    glBindVertexArray(0);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, NULL);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glVertexAttribPointer(0, 4, GL_HALF_FLOAT, GL_FALSE, 0, NULL);
    EXPECT(glGetError() == GL_INVALID_ENUM);

    const EGLint es3_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glViewport(0, 0, W, H);
    es3_integers();
    es3_instances();
    es3_restart();
    es3_formats();
    es3_vertex_id();

    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
    glViewport(0, 0, W, H);
    core33();

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_vertex_arrays: ok");
    return 0;
}
