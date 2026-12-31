// GL 4.2: what KHR-GL42 leaves: base instances over divisors, indirect ones too, images of the kinds
// ES lacks and of mutable textures at units glUniform1i sets, image writes of every stage before the rasterizer, a capture's
// writes made once, tests that come after the fragment stage, fragment outputs the link places, and blocks past
// two stages'; compressed formats and their pixel storage.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected 0x%x\n", __FILE__, __LINE__, e, (wanted)); exit(1); } } while (0)
#define NO_ERROR() ERROR_IS(GL_NO_ERROR)
#define PROC(ret, name, ...) typedef ret (*name##_proc)(__VA_ARGS__); static name##_proc name
#define GL_TEXTURE_1D 0x0DE0
#define GL_TEXTURE_1D_ARRAY 0x8C18
#define GL_TEXTURE_RECTANGLE 0x84F5
#define GL_ACTIVE_ATOMIC_COUNTER_BUFFERS 0x92D9
#define GL_UNIFORM_ATOMIC_COUNTER_BUFFER_INDEX 0x92DA
#define GL_ATOMIC_COUNTER_BUFFER_DATA_SIZE 0x92C4
#define GL_ATOMIC_COUNTER_BUFFER_ACTIVE_ATOMIC_COUNTERS 0x92C5
#define GL_ATOMIC_COUNTER_BUFFER_REFERENCED_BY_FRAGMENT_SHADER 0x92CB
PROC(void, glDrawArraysInstancedBaseInstance, GLenum, GLint, GLsizei, GLsizei, GLuint);
PROC(void, glDrawElementsInstancedBaseInstance, GLenum, GLsizei, GLenum, const void *, GLsizei, GLuint);
PROC(void, glDrawElementsInstancedBaseVertexBaseInstance, GLenum, GLsizei, GLenum, const void *, GLsizei, GLint, GLuint);
PROC(void, glGetActiveAtomicCounterBufferiv, GLuint, GLuint, GLenum, GLint *);
PROC(void, glTexImage1D, GLenum, GLint, GLint, GLsizei, GLint, GLenum, GLenum, const void *);
PROC(void, glGetCompressedTexImage, GLenum, GLint, void *);
#define GL_COMPRESSED_RED_RGTC1 0x8DBB
#define GL_COMPRESSED_RGBA_BPTC_UNORM 0x8E8C
#define GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM 0x8E8D
#define GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT 0x8E8E
#define GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT 0x8E8F
#define GL_UNPACK_COMPRESSED_BLOCK_WIDTH 0x9127     // height, depth and size follow
#define GL_PACK_COMPRESSED_BLOCK_WIDTH 0x912B
PROC(void, glGetTexImage, GLenum, GLint, GLenum, GLenum, void *);
#define SIZE 32
static int metal;

// A program of `stages` texts, in the order of `kinds` (nil ones left out), capturing `captured` when it is not nil.
static GLuint program_of(const char *vs, const char *tcs, const char *tes, const char *gs, const char *fs, const char *captured) {
    const char *texts[5] = {vs, tcs, tes, gs, fs};
    const GLenum kinds[5] = {GL_VERTEX_SHADER, GL_TESS_CONTROL_SHADER, GL_TESS_EVALUATION_SHADER, GL_GEOMETRY_SHADER, GL_FRAGMENT_SHADER};
    GLuint program = glCreateProgram();
    char log[4096] = "";
    GLint status = 0;
    for (int k = 0; k < 5; k++) {
        if (!texts[k]) continue;
        GLuint shader = glCreateShader(kinds[k]);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        if (!status) { fprintf(stderr, "compile failed:\n%s\n%s\n", log, texts[k]); exit(1); }
        glAttachShader(program, shader);
    }
    if (captured) glTransformFeedbackVaryings(program, 1, &captured, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (!status) { fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    return program;
}

static void pixel_is(int x, int y, int r, int g, int b, int line) {
    uint8_t p[4];
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    if (abs(p[0] - r) > 1 || abs(p[1] - g) > 1 || abs(p[2] - b) > 1) {
        fprintf(stderr, "line %d: pixel %d, %d is %d %d %d, expected %d %d %d\n", line, x, y, p[0], p[1], p[2], r, g, b);
        exit(1);
    }
}

static GLuint buffer_of(GLenum target, size_t bytes, const void *data) {
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBuffer(target, buffer);
    glBufferData(target, (GLsizeiptr)bytes, data, GL_DYNAMIC_DRAW);
    return buffer;
}

static uint32_t word_of(GLenum target, GLuint buffer, int at) {
    glBindBuffer(target, buffer);
    const uint32_t *words = glMapBufferRange(target, 4 * at, 4, GL_MAP_READ_BIT);
    EXPECT(words);
    uint32_t word = *words;
    glUnmapBuffer(target);
    return word;
}

static const char *whole = "#version 420 core\n"
    "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }";

// Instances at rows of an array with a divisor, columns by gl_InstanceID, which a base instance leaves from 0.
static void base_instances(void) {
    GLuint program = program_of("#version 420 core\nlayout(location = 0) in float row; layout(location = 1) in vec3 tint; flat out vec3 c;\n"
        "void main() { c = tint; gl_Position = vec4((vec2(gl_InstanceID, row) * 2.0 + 1.5) / 16.0 - 1.0, 0, 1); }", NULL, NULL, NULL,
        "#version 420 core\nflat in vec3 c; out vec4 o; void main() { o = vec4(c, 1); }", NULL);
    float rows[8] = {0, 1, 2, 3, 4, 5, 6, 7}, tints[8][3];
    for (int k = 0; k < 8; k++) { tints[k][0] = k / 7.0f; tints[k][1] = 1; tints[k][2] = 0; }
    GLuint vao, row, tint, indices, commands;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    row = buffer_of(GL_ARRAY_BUFFER, sizeof rows, rows);
    glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, 0, NULL);
    tint = buffer_of(GL_ARRAY_BUFFER, sizeof tints, tints);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribDivisor(0, 1);
    glVertexAttribDivisor(1, 2);
    const uint16_t index[2] = {0, 5};
    indices = buffer_of(GL_ELEMENT_ARRAY_BUFFER, sizeof index, index);
    glUseProgram(program);
    glViewport(0, 0, SIZE, SIZE);
    for (int how = 0; how < 5; how++) {
        glClear(GL_COLOR_BUFFER_BIT);
        const uint32_t arrays[4] = {1, 3, 0, 4}, elements[5] = {1, 3, 0, 0, 4};
        commands = 0;
        if (how == 0) glDrawArraysInstancedBaseInstance(GL_POINTS, 0, 1, 3, 4);
        if (how == 1) glDrawElementsInstancedBaseInstance(GL_POINTS, 1, GL_UNSIGNED_SHORT, NULL, 3, 4);
        if (how == 2) glDrawElementsInstancedBaseVertexBaseInstance(GL_POINTS, 1, GL_UNSIGNED_SHORT, NULL, 3, 7, 4);
        if (how == 3) { commands = buffer_of(GL_DRAW_INDIRECT_BUFFER, sizeof arrays, arrays); glDrawArraysIndirect(GL_POINTS, NULL); }
        if (how == 4) { commands = buffer_of(GL_DRAW_INDIRECT_BUFFER, sizeof elements, elements); glDrawElementsIndirect(GL_POINTS, GL_UNSIGNED_SHORT, NULL); }
        NO_ERROR();
        // Points two pixels apart: instance i at column i, row 4 + i, its tint 4 + i / 2's.
        for (int i = 0; i < 3; i++) pixel_is(2 * i + 1, 2 * (4 + i) + 1, 255 * (4 + i / 2) / 7, 255, 0, __LINE__ * 100 + how);
        pixel_is(1, 1, 0, 0, 0, __LINE__);
        if (commands) glDeleteBuffers(1, &commands);
    }
    // The base instance is that draw's alone.
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArraysInstanced(GL_POINTS, 0, 1, 1);
    pixel_is(1, 1, 0, 255, 0, __LINE__);
    glDeleteBuffers(1, &row);
    glDeleteBuffers(1, &tint);
    glDeleteBuffers(1, &indices);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
}

// A mutable texture of `kind` with one level of R32UI zeros, 16 texels wide.
static GLuint words_texture(GLenum kind, int height, int depth) {
    static const uint32_t zeros[16 * 16 * 12];
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(kind, texture);
    if (kind == GL_TEXTURE_1D) glTexImage1D(kind, 0, GL_R32UI, 16, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, zeros);
    else if (depth == 0) glTexImage2D(kind, 0, GL_R32UI, 16, height, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, zeros);
    else glTexImage3D(kind, 0, GL_R32UI, 16, height, depth, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, zeros);
    return texture;
}

static void image_kinds(void) {
    GLuint vao, program = program_of(whole, NULL, NULL, NULL, "#version 420 core\n"
        "layout(r32ui, binding = 3) uniform uimage1D line; layout(r32ui) uniform uimage1DArray lines; layout(r32ui) uniform uimage2DRect sheet;\n"
        "layout(r32ui) uniform uimage2D pair[2]; layout(r32ui) uniform uimageCubeArray cubes; out vec4 o;\n"
        "void main() { ivec2 p = ivec2(gl_FragCoord.xy); uint v = uint(p.x + 16 * p.y); if (p.y == 0) imageStore(line, p.x, uvec4(v + 1u));\n"
        "    if (p.y < 3) imageStore(lines, p, uvec4(v + 2u)); imageAtomicAdd(sheet, p, v + 3u); imageStore(pair[0], p, uvec4(v + 4u)); imageStore(pair[1], p, uvec4(v + 5u));\n"
        "    for (int f = 0; f < 12; f++) imageStore(cubes, ivec3(p, f), uvec4(v + uint(1000 * f))); o = vec4(0, 1, 0, 1); }", NULL);
    static uint32_t got[16 * 16 * 12];
    const GLenum kinds[6] = {GL_TEXTURE_1D, GL_TEXTURE_1D_ARRAY, GL_TEXTURE_RECTANGLE, GL_TEXTURE_2D, GL_TEXTURE_2D, GL_TEXTURE_CUBE_MAP_ARRAY};
    const int heights[6] = {1, 3, 16, 16, 16, 16}, depths[6] = {0, 0, 0, 0, 0, 12}, units[6] = {3, 0, 7, 5, 2, 1};
    GLuint textures[6];
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glUseProgram(program);
    GLint pair = glGetUniformLocation(program, "pair"), value = -1;
    const GLint two[2] = {5, 2};
    glGetUniformiv(program, glGetUniformLocation(program, "line"), &value);
    EXPECT(value == 3);
    glUniform1i(glGetUniformLocation(program, "lines"), 0);
    glUniform1i(glGetUniformLocation(program, "sheet"), 7);
    glUniform1iv(pair, 2, two);
    glUniform1i(glGetUniformLocation(program, "cubes"), 1);
    glGetUniformiv(program, pair + 1, &value);
    EXPECT(value == 2);
    NO_ERROR();
    glUniform1i(pair, 16);
    ERROR_IS(GL_INVALID_VALUE);
    glUniform1i(pair, -1);
    ERROR_IS(GL_INVALID_VALUE);
    glUniform1f(pair, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    for (int k = 0; k < 6; k++) {
        textures[k] = words_texture(kinds[k], heights[k], depths[k]);
        glBindImageTexture((GLuint)units[k], textures[k], 0, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
    }
    glViewport(0, 0, 16, 16);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    NO_ERROR();
    for (int k = 0; k < 6; k++) {
        glBindTexture(kinds[k], textures[k]);
        glGetTexImage(kinds[k], 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
        NO_ERROR();
        for (int at = 0; at < 16 * heights[k] * (depths[k] ? depths[k] : 1); at++) {
            uint32_t wanted = k == 5 ? (uint32_t)(at % 256 + 1000 * (at / 256)) : (uint32_t)(at + k + 1);
            if (got[at] != wanted) { fprintf(stderr, "image %d: texel %d is %u, expected %u\n", k, at, got[at], wanted); exit(1); }
        }
    }
    // A respecified level is the unit's.
    static uint32_t level[16 * 16];
    for (int k = 0; k < 256; k++) level[k] = 7;
    glBindTexture(GL_TEXTURE_RECTANGLE, textures[2]);
    glTexImage2D(GL_TEXTURE_RECTANGLE, 0, GL_R32UI, 16, 16, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, level);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    glGetTexImage(GL_TEXTURE_RECTANGLE, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
    EXPECT(got[0] == 10 && got[255] == 265);
    glDeleteTextures(6, textures);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glViewport(0, 0, SIZE, SIZE);
}

// Every stage before the rasterizer writes an image, with nothing rasterized.
static void stages_write(void) {
    GLuint vao, texture[4], program = program_of("#version 420 core\nlayout(r32ui) uniform uimage2D i;\n"
        "void main() { imageStore(i, ivec2(gl_VertexID, 0), uvec4(11)); gl_Position = vec4(0, 0, 0, 1); }",
        "#version 420 core\nlayout(vertices = 1) out; layout(r32ui, binding = 1) uniform uimage2D j;\n"
        "void main() { gl_TessLevelInner[0] = 1; gl_TessLevelInner[1] = 1; for (int k = 0; k < 4; k++) gl_TessLevelOuter[k] = 1;\n"
        "    imageStore(j, ivec2(gl_PrimitiveID, 1), uvec4(22)); }",
        "#version 420 core\nlayout(triangles, point_mode) in; layout(r32ui, binding = 2) uniform uimage2D k;\n"
        "void main() { imageStore(k, ivec2(gl_PrimitiveID, 2), uvec4(33)); gl_Position = vec4(0, 0, 0, 1); }",
        "#version 420 core\nlayout(points) in; layout(points, max_vertices = 1) out; layout(r32ui, binding = 3) uniform uimage2D l;\n"
        "void main() { imageStore(l, ivec2(gl_PrimitiveIDIn, 3), uvec4(44)); }", NULL, NULL);
    static uint32_t got[16 * 16];
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    for (int k = 0; k < 4; k++) {
        texture[k] = words_texture(GL_TEXTURE_2D, 16, 0);
        glBindImageTexture((GLuint)k, texture[k], 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    }
    glUseProgram(program);
    glEnable(GL_RASTERIZER_DISCARD);
    glPatchParameteri(GL_PATCH_VERTICES, 1);
    glDrawArrays(GL_PATCHES, 0, 1);
    glDisable(GL_RASTERIZER_DISCARD);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    for (int k = 0; k < 4; k++) {
        glBindTexture(GL_TEXTURE_2D, texture[k]);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
        if (got[16 * k] != (uint32_t)(11 * (k + 1))) { fprintf(stderr, "stage %d wrote %u\n", k, got[16 * k]); exit(1); }
    }
    NO_ERROR();
    glPatchParameteri(GL_PATCH_VERTICES, 3);
    glDeleteTextures(4, texture);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
}

// A tessellated capture without rasterizing: the evaluation stage's counter counts its vertices once.
static void counted_once(void) {
    GLuint vao, program = program_of("#version 420 core\nvoid main() { gl_Position = vec4(0, 0, 0, 1); }", NULL,
        "#version 420 core\nlayout(triangles) in; layout(binding = 0, offset = 128) uniform atomic_uint n; flat out uint v;\n"
        "void main() { v = atomicCounterIncrement(n); gl_Position = vec4(gl_TessCoord, 1); }", NULL,
        "#version 420 core\nout vec4 o; void main() { o = vec4(1); }", "v");
    uint32_t start[34] = {0};
    start[32] = 100;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    GLuint counter = buffer_of(GL_ATOMIC_COUNTER_BUFFER, sizeof start, start), captured = buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, 64, NULL);
    glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 0, counter);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, captured);
    glUseProgram(program);
    glPatchParameteri(GL_PATCH_VERTICES, 3);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_PATCHES, 0, 3);
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    NO_ERROR();
    uint32_t sum = 0;
    for (int k = 0; k < 3; k++) sum += word_of(GL_TRANSFORM_FEEDBACK_BUFFER, captured, k);
    EXPECT(sum == 303);
    EXPECT(word_of(GL_ATOMIC_COUNTER_BUFFER, counter, 32) == 103);
    glDeleteBuffers(1, &counter);
    glDeleteBuffers(1, &captured);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
}

// Depth and stencil tests come after a fragment stage that writes, one that then discards too, unless it asks them first.
static void late_tests(void) {
    const char *forms[4] = {"", "layout(early_fragment_tests) in;\n", "", "layout(early_fragment_tests) in;\n"};
    GLuint vao, texture, depth, target, color;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenFramebuffers(1, &target);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 16, 16);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 16, 16);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, 16, 16);
    // (MoltenVK's own Metal tests a stage that always discards first: a deviation of host Vulkan.)
    for (int form = 0; form < (metal ? 4 : 2); form++) {
        char text[1024];
        snprintf(text, sizeof text, "#version 420 core\n%slayout(r32ui) uniform uimage2D i; out vec4 o;\n"
            "void main() { imageStore(i, ivec2(gl_FragCoord.xy), uvec4(1)); %s }", forms[form], form < 2 ? "o = vec4(1);" : "discard;");
        for (int stencil = 0; stencil < 2; stencil++) {
            GLuint program = program_of(whole, NULL, NULL, NULL, text, NULL);
            static uint32_t got[16 * 16];
            texture = words_texture(GL_TEXTURE_2D, 16, 0);
            glBindImageTexture(0, texture, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
            glUseProgram(program);
            glClearDepthf(0.25f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
            if (stencil) { glEnable(GL_STENCIL_TEST); glStencilFunc(GL_EQUAL, 1, 0xff); } else glEnable(GL_DEPTH_TEST);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glDisable(GL_STENCIL_TEST);
            glDisable(GL_DEPTH_TEST);
            glMemoryBarrier(GL_ALL_BARRIER_BITS);
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, got);
            NO_ERROR();
            if (got[37] != (form & 1 ? 0u : 1u)) { fprintf(stderr, "late tests: form %d, stencil %d wrote %u\n", form, stencil, got[37]); exit(1); }
            glDeleteProgram(program);
            glDeleteTextures(1, &texture);
        }
    }
    glClearDepthf(1);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &target);
    glDeleteRenderbuffers(1, &depth);
    glDeleteRenderbuffers(1, &color);
    glDeleteVertexArrays(1, &vao);
    glViewport(0, 0, SIZE, SIZE);
}

// Outputs the link places around the ones the shader does; the counters' queries.
static void placed_and_counted(void) {
    GLuint program = program_of(whole, NULL, NULL, NULL, "#version 420 core\nout vec4 a; layout(location = 1) out vec4 b; out vec4 c[2];\n"
        "layout(binding = 2, offset = 4) uniform atomic_uint n[3]; void main() { a = b = c[0] = c[1] = vec4(atomicCounter(n[1])); }", NULL);
    GLint value = 0;
    EXPECT(glGetFragDataLocation(program, "a") == 0 && glGetFragDataLocation(program, "b") == 1 && glGetFragDataLocation(program, "c") == 2);
    glGetProgramiv(program, GL_ACTIVE_ATOMIC_COUNTER_BUFFERS, &value); EXPECT(value == 1);
    glGetActiveAtomicCounterBufferiv(program, 0, GL_ATOMIC_COUNTER_BUFFER_BINDING, &value); EXPECT(value == 2);
    glGetActiveAtomicCounterBufferiv(program, 0, GL_ATOMIC_COUNTER_BUFFER_DATA_SIZE, &value); EXPECT(value == 16);
    glGetActiveAtomicCounterBufferiv(program, 0, GL_ATOMIC_COUNTER_BUFFER_ACTIVE_ATOMIC_COUNTERS, &value); EXPECT(value == 1);
    glGetActiveAtomicCounterBufferiv(program, 0, GL_ATOMIC_COUNTER_BUFFER_REFERENCED_BY_FRAGMENT_SHADER, &value); EXPECT(value == 1);
    const char *name = "n";
    GLuint index = 99;
    glGetUniformIndices(program, 1, &name, &index);
    glGetActiveUniformsiv(program, 1, &index, GL_UNIFORM_ATOMIC_COUNTER_BUFFER_INDEX, &value); EXPECT(value == 0);
    glGetActiveUniformsiv(program, 1, &index, GL_UNIFORM_OFFSET, &value); EXPECT(value == 4);
    NO_ERROR();
    glGetActiveAtomicCounterBufferiv(program, 1, GL_ATOMIC_COUNTER_BUFFER_BINDING, &value);
    ERROR_IS(GL_INVALID_VALUE);
    glDeleteProgram(program);
}

// Fourteen blocks a stage, those of two stages and (Metal) a geometry stage's each its own.
static void many_blocks(void) {
    char texts[3][512];
    const char *names[3] = {"v", "g", "f"};
    for (int k = 0; k < 3; k++) {
        int n = snprintf(texts[k], sizeof texts[k], "#version 420 core\nlayout(std140, binding = %d) uniform %sb { float x; } %s[14];\n", 14 * k, names[k], names[k]);
        n += snprintf(texts[k] + n, sizeof texts[k] - (size_t)n, k == 0 ? "%s" : k == 1 ? "layout(triangles) in; layout(triangle_strip, max_vertices = 3) out; in float s[]; out float t;\n%s" :
            metal ? "in float t; out vec4 o;\n%s" : "in float s; out vec4 o;\n%s", k == 0 ? "out float s;\n" : "");
        n += snprintf(texts[k] + n, sizeof texts[k] - (size_t)n, "float sum() { float n = 0.0; ");
        for (int b = 0; b < 14; b++) n += snprintf(texts[k] + n, sizeof texts[k] - (size_t)n, "n+=%s[%d].x;", names[k], b);
        n += snprintf(texts[k] + n, sizeof texts[k] - (size_t)n, "return n; }\n%s", k == 0 ? "void main() { s = sum(); gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }"
            : k == 1 ? "void main() { for (int k = 0; k < 3; k++) { gl_Position = gl_in[k].gl_Position; t = s[k] + sum(); EmitVertex(); } }"
            : metal ? "void main() { o = vec4((t + sum()) / 1000.0, 0, 1, 1); }" : "void main() { o = vec4((s + sum()) / 1000.0, 0, 1, 1); }");
        EXPECT(n < (int)sizeof texts[k]);
    }
    GLuint vao, program = program_of(texts[0], NULL, NULL, metal ? texts[1] : NULL, texts[2], NULL);
    float data[42 * 64] = {0};
    int total = 0;
    for (int k = 0; k < 42; k++) { data[64 * k] = (float)k; if (metal || k < 14 || k >= 28) total += k; }
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    GLuint buffer = buffer_of(GL_UNIFORM_BUFFER, sizeof data, data);
    for (int k = 0; k < 42; k++) glBindBufferRange(GL_UNIFORM_BUFFER, (GLuint)k, buffer, 256 * k, 16);
    glUseProgram(program);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    NO_ERROR();
    pixel_is(16, 16, (int)(255.0 * total / 1000.0 + 0.5), 0, 255, __LINE__);
    glDeleteBuffers(1, &buffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
}

static float sampled(float a, float b) { return a < b ? b - a : a - b; }

// GL 4.2's compressed formats: BC7 and BC6H from uncompressed data as the GPU decodes them (read back, and sampled), part of a
// level replaced so, blocks given and taken with gaps between them, and what is refused.
static void compressed(void) {
    static float in[16 * 16 * 4], out[16 * 16 * 4];
    const GLenum formats[4] = {GL_COMPRESSED_RGBA_BPTC_UNORM, GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM, GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT, GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT};
    GLuint program = program_of("#version 420\nvoid main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }", NULL, NULL, NULL,
        "#version 420\nlayout(binding = 0) uniform sampler2D s; out vec4 o; void main() { o = texelFetch(s, ivec2(gl_FragCoord.xy) / 2, 0) / 4.0; }", NULL);
    GLuint vao;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glUseProgram(program);
    for (int f = 0; f < 4; f++) {
        // Ramps across and down, one against the other: to 1, or (halves, mixed by their bits: away from 0) from 1 to 4, a signed
        // one's to -4.
        float scale = f < 2 ? 1 : 4;
        for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
            float *t = in + 4 * (16 * y + x), ramp = (float)(x + y) / 30;
            t[0] = f < 2 ? ramp : 1 + 3 * ramp; t[1] = f < 2 ? 1 - ramp : 4 - 3 * ramp; t[2] = f == 3 ? -t[0] : scale / 2; t[3] = f < 2 ? 1 - ramp / 2 : 1;
        }
        GLuint texture;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)formats[f], 16, 16, 0, GL_RGBA, GL_FLOAT, in);
        NO_ERROR();
        for (int pass = 0; pass < 2; pass++) {
            // Read before a draw makes its image, and after.
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, out);
            NO_ERROR();
            for (int k = 0; k < 16 * 16 * 4; k++) if (sampled(in[k], out[k]) > 0.03f * scale) { fprintf(stderr, "format %d, value %d: %f, given %f\n", f, k, out[k], in[k]); exit(1); }
            if (pass == 0) glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        if (f == 0 || f == 2) for (int k = 0; k < 16; k += 5) {
            float *t = in + 4 * (16 * k + k);
            uint8_t p[4];
            glReadPixels(2 * k, 2 * k, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
            for (int c = 0; c < 3; c++) if (sampled((float)p[c], t[c] / 4 * 255) >= 0.03f * 255) { fprintf(stderr, "format %d, texel %d: %d, expected %f\n", f, k, p[c], t[c] / 4 * 255); exit(1); }
        }
        // One block replaced, its neighbours kept.
        float kept = in[4 * (16 * 8 + 3)];
        for (int k = 0; k < 64; k++) in[k] = scale;
        glTexSubImage2D(GL_TEXTURE_2D, 0, 4, 8, 4, 4, GL_RGBA, GL_FLOAT, in);
        NO_ERROR();
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, out);
        EXPECT(sampled(out[4 * (16 * 8 + 4)], scale) < 0.01f * scale && sampled(out[4 * (16 * 11 + 7) + 1], scale) < 0.01f * scale);
        EXPECT(sampled(out[4 * (16 * 8 + 3)], kept) < 0.03f * scale);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 2, 0, 4, 4, GL_RGBA, GL_FLOAT, in);
        ERROR_IS(GL_INVALID_OPERATION);
        glDeleteTextures(1, &texture);
    }
    // Two rows of two blocks among three a row, past a row and a block: read tightly, then written with gaps of its own.
    uint8_t blocks[8 * 9], tight[8 * 4], spread[8 * 9];
    for (int k = 0; k < 72; k++) blocks[k] = (uint8_t)(k * 7 + 1);
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    const GLint sizes[4] = {4, 4, 1, 8};
    for (GLenum k = 0; k < 4; k++) glPixelStorei(GL_UNPACK_COMPRESSED_BLOCK_WIDTH + k, sizes[k]);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 12);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 4);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 4);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RED_RGTC1, 8, 8, 0, 32, blocks);
    NO_ERROR();
    glGetCompressedTexImage(GL_TEXTURE_2D, 0, tight);
    NO_ERROR();
    EXPECT(!memcmp(tight, blocks + 32, 16) && !memcmp(tight + 16, blocks + 56, 16));
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 3);
    glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 8, 8, GL_COMPRESSED_RED_RGTC1, 32, blocks);
    ERROR_IS(GL_INVALID_OPERATION);
    for (GLenum k = 0; k < 4; k++) { glPixelStorei(GL_UNPACK_COMPRESSED_BLOCK_WIDTH + k, 0); glPixelStorei(GL_PACK_COMPRESSED_BLOCK_WIDTH + k, sizes[k]); }
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_ROW_LENGTH, 12);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 4);
    glPixelStorei(GL_PACK_SKIP_ROWS, 4);
    memset(spread, 0, sizeof spread);
    glGetCompressedTexImage(GL_TEXTURE_2D, 0, spread);
    NO_ERROR();
    for (int k = 0; k < 72; k++) EXPECT(spread[k] == ((k >= 32 && k < 48) || k >= 56 ? blocks[k] : 0));
    for (GLenum k = 0; k < 4; k++) glPixelStorei(GL_PACK_COMPRESSED_BLOCK_WIDTH + k, 0);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    // Slices of a 3D texture, BC7's alone.
    glDeleteTextures(1, &texture);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_3D, texture);
    glTexStorage3D(GL_TEXTURE_3D, 1, GL_COMPRESSED_RGBA_BPTC_UNORM, 8, 8, 2);
    NO_ERROR();
    static uint8_t slices[2 * 8 * 8 * 4], back[2 * 8 * 8 * 4];
    memset(slices, 40, 256);
    memset(slices + 256, 200, 256);
    glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 8, 8, 2, GL_RGBA, GL_UNSIGNED_BYTE, slices);
    glGetTexImage(GL_TEXTURE_3D, 0, GL_RGBA, GL_UNSIGNED_BYTE, back);
    NO_ERROR();
    for (int k = 0; k < 512; k++) EXPECT(abs(back[k] - slices[k]) <= 1);
    glDeleteTextures(1, &texture);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
}

// One part alone by its number.
int main(int argc, char **argv) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glDrawArraysInstancedBaseInstance = (glDrawArraysInstancedBaseInstance_proc)eglGetProcAddress("glDrawArraysInstancedBaseInstance");
    EXPECT(glDrawArraysInstancedBaseInstance);
    glDrawElementsInstancedBaseInstance = (glDrawElementsInstancedBaseInstance_proc)eglGetProcAddress("glDrawElementsInstancedBaseInstance");
    EXPECT(glDrawElementsInstancedBaseInstance);
    glDrawElementsInstancedBaseVertexBaseInstance = (glDrawElementsInstancedBaseVertexBaseInstance_proc)eglGetProcAddress("glDrawElementsInstancedBaseVertexBaseInstance");
    EXPECT(glDrawElementsInstancedBaseVertexBaseInstance);
    glGetActiveAtomicCounterBufferiv = (glGetActiveAtomicCounterBufferiv_proc)eglGetProcAddress("glGetActiveAtomicCounterBufferiv");
    EXPECT(glGetActiveAtomicCounterBufferiv);
    glTexImage1D = (glTexImage1D_proc)eglGetProcAddress("glTexImage1D");
    EXPECT(glTexImage1D);
    glGetTexImage = (glGetTexImage_proc)eglGetProcAddress("glGetTexImage");
    EXPECT(glGetTexImage);
    glGetCompressedTexImage = (glGetCompressedTexImage_proc)eglGetProcAddress("glGetCompressedTexImage");
    EXPECT(glGetCompressedTexImage);
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, SIZE, SIZE);
    const char *target = getenv("TEZHIP_GL_TARGET");
    metal = !target || strcmp(target, "vulkan") != 0;
    void (*const parts[8])(void) = {base_instances, image_kinds, placed_and_counted, many_blocks, compressed, late_tests, stages_write, counted_once};
    for (int k = 0; k < (metal ? 8 : 6); k++) if (argc < 2 || atoi(argv[1]) == k) parts[k]();
    eglTerminate(display);
    puts("gl_core42: ok");
    return 0;
}
