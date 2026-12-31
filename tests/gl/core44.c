// GL 4.4: immutable buffer storage and maps that stay while draws read and write them, the binds of several
// binding points, texture clears, query results written into buffers, mirrored clamps, packed float vertices and stencil
// index textures.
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
PROC(void, glGetTexImage, GLenum, GLint, GLenum, GLenum, void *);
PROC(void, glBufferStorage, GLenum, GLsizeiptr, const void *, GLbitfield);
PROC(void, glClearTexImage, GLuint, GLint, GLenum, GLenum, const void *);
PROC(void, glClearTexSubImage, GLuint, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *);
PROC(void, glBindBuffersBase, GLenum, GLuint, GLsizei, const GLuint *);
PROC(void, glBindBuffersRange, GLenum, GLuint, GLsizei, const GLuint *, const GLintptr *, const GLsizeiptr *);
PROC(void, glBindTextures, GLuint, GLsizei, const GLuint *);
PROC(void, glBindSamplers, GLuint, GLsizei, const GLuint *);
PROC(void, glBindImageTextures, GLuint, GLsizei, const GLuint *);
PROC(void, glBindVertexBuffers, GLuint, GLsizei, const GLuint *, const GLintptr *, const GLsizei *);
PROC(void, glGetQueryObjectui64v, GLuint, GLenum, GLuint64 *);
PROC(void, glGetQueryObjectiv, GLuint, GLenum, GLint *);
PROC(void, glVertexAttribP3ui, GLuint, GLenum, GLboolean, GLuint);
#define GL_MAP_PERSISTENT_BIT 0x40
#define GL_MAP_COHERENT_BIT 0x80
#define GL_DYNAMIC_STORAGE_BIT 0x100
#define GL_CLIENT_STORAGE_BIT 0x200
#define GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT 0x4000
#define GL_BUFFER_IMMUTABLE_STORAGE 0x821F
#define GL_BUFFER_STORAGE_FLAGS 0x8220
#define GL_QUERY_BUFFER 0x9192
#define GL_QUERY_BUFFER_BINDING 0x9193
#define GL_QUERY_RESULT_NO_WAIT 0x9194
#define GL_SAMPLES_PASSED 0x8914
#define GL_MIRROR_CLAMP_TO_EDGE 0x8743
#define GL_TEXTURE_1D_ARRAY 0x8C18
#define SIZE 32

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

static void nearest(GLenum target) {
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, 0);
}

static const char *whole = "#version 440 core\n"
    "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }";

static const char *painted = "#version 440 core\n"
    "layout(std140, binding = 1) uniform Paint { vec4 color; };\n"
    "out vec4 o;\n"
    "void main() { o = color; }";

// What glBufferStorage takes, refuses and answers.
static void storage(void) {
    GLuint buffer;
    GLint value = 0;
    uint32_t words[4] = {1, 2, 3, 4};
    glGenBuffers(1, &buffer);
    glBufferStorage(GL_ARRAY_BUFFER, 16, words, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferStorage(GL_ARRAY_BUFFER, 0, words, 0);
    ERROR_IS(GL_INVALID_VALUE);
    glBufferStorage(GL_ARRAY_BUFFER, 16, words, GL_MAP_PERSISTENT_BIT);
    ERROR_IS(GL_INVALID_VALUE);
    glBufferStorage(GL_ARRAY_BUFFER, 16, words, GL_MAP_READ_BIT | GL_MAP_COHERENT_BIT);
    ERROR_IS(GL_INVALID_VALUE);
    glBufferStorage(GL_ARRAY_BUFFER, 16, words, GL_MAP_INVALIDATE_RANGE_BIT);
    ERROR_IS(GL_INVALID_VALUE);
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_IMMUTABLE_STORAGE, &value);
    EXPECT(value == 0);
    glBufferStorage(GL_ARRAY_BUFFER, 16, words, GL_MAP_READ_BIT | GL_CLIENT_STORAGE_BIT);
    NO_ERROR();
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_IMMUTABLE_STORAGE, &value);
    EXPECT(value == 1);
    glGetBufferParameteriv(GL_ARRAY_BUFFER, GL_BUFFER_STORAGE_FLAGS, &value);
    EXPECT(value == (GL_MAP_READ_BIT | GL_CLIENT_STORAGE_BIT));
    glBufferStorage(GL_ARRAY_BUFFER, 16, words, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glBufferData(GL_ARRAY_BUFFER, 16, words, GL_STATIC_DRAW);
    ERROR_IS(GL_INVALID_OPERATION);
    glBufferSubData(GL_ARRAY_BUFFER, 0, 4, words);
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(!glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, GL_MAP_WRITE_BIT));
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(!glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT));
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(!glMapBufferRange(GL_ARRAY_BUFFER, 0, 0, GL_MAP_READ_BIT));
    ERROR_IS(GL_INVALID_OPERATION);
    // Its contents, and the copies that write it whatever its flags are.
    EXPECT(word_of(GL_ARRAY_BUFFER, buffer, 2) == 3);
    const uint32_t nine = 9;
    GLuint source = buffer_of(GL_COPY_READ_BUFFER, 4, &nine);
    glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_ARRAY_BUFFER, 0, 8, 4);
    NO_ERROR();
    EXPECT(word_of(GL_ARRAY_BUFFER, buffer, 2) == 9);
    // A mutable buffer's flags.
    glGetBufferParameteriv(GL_COPY_READ_BUFFER, GL_BUFFER_STORAGE_FLAGS, &value);
    EXPECT(value == (GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_DYNAMIC_STORAGE_BIT));
    glDeleteBuffers(1, &buffer);
    glDeleteBuffers(1, &source);
    // One that takes glBufferSubData while the GPU reads it.
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferStorage(GL_ARRAY_BUFFER, 16, NULL, GL_DYNAMIC_STORAGE_BIT | GL_MAP_READ_BIT);
    glBufferSubData(GL_ARRAY_BUFFER, 4, 4, words + 3);
    NO_ERROR();
    EXPECT(word_of(GL_ARRAY_BUFFER, buffer, 1) == 4);
    glDeleteBuffers(1, &buffer);
}

static void *kept(GLenum target, size_t bytes, GLbitfield access, GLuint *buffer) {
    glGenBuffers(1, buffer);
    glBindBuffer(target, *buffer);
    glBufferStorage(target, (GLsizeiptr)bytes, NULL, access | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT | GL_DYNAMIC_STORAGE_BIT);
    void *p = glMapBufferRange(target, 0, (GLsizeiptr)bytes, access | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT);
    NO_ERROR();
    EXPECT(p);
    return p;
}

// Uniforms, vertices (some of a type converted for the draw) and restarting indices written through maps between draws, a
// shader's writes read through one, and calls that write a mapped buffer.
static void persistent(void) {
    GLuint uniforms, positions, bytes, indices, results;
    float *color = kept(GL_UNIFORM_BUFFER, 1024, GL_MAP_WRITE_BIT, &uniforms);
    float *place = kept(GL_ARRAY_BUFFER, 1024, GL_MAP_WRITE_BIT, &positions);
    int8_t *shade = kept(GL_COPY_READ_BUFFER, 1024, GL_MAP_WRITE_BIT, &bytes);
    uint8_t *index = kept(GL_ELEMENT_ARRAY_BUFFER, 1024, GL_MAP_WRITE_BIT, &indices);
    volatile uint32_t *result = kept(GL_SHADER_STORAGE_BUFFER, 256, GL_MAP_READ_BIT | GL_MAP_WRITE_BIT, &results);
    GLuint program = program_of("#version 440 core\n"
        "layout(location = 0) in vec2 p;\n"
        "layout(location = 1) in vec3 s;\n"
        "out vec3 shade;\n"
        "void main() { shade = s; gl_Position = vec4(p, 0, 1); }", NULL, NULL, NULL, "#version 440 core\n"
        "layout(std140, binding = 1) uniform Paint { vec4 color; };\n"
        "layout(std430, binding = 2) buffer Count { uint count; };\n"
        "in vec3 shade;\n"
        "out vec4 o;\n"
        "void main() { atomicAdd(count, 1u); o = vec4(color.rgb * shade, 1); }", NULL);
    glUseProgram(program);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, results);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, bytes);
    // Three signed scaled bytes, tightly packed: no target reads them as they are.
    glVertexAttribPointer(1, 3, GL_BYTE, GL_FALSE, 3, 0);
    glEnableVertexAttribArray(1);
    glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    // The left half's and the right half's quads, apart in every buffer: the draws of one pass read what was written before each.
    static const float left[8] = {-1, -1, 0, -1, -1, 1, 0, 1};
    result[0] = 0;
    for (int round = 0; round < 3; round++) {
        glClear(GL_COLOR_BUFFER_BIT);
        for (int half = 0; half < 2; half++) {
            for (int k = 0; k < 8; k++) place[8 * half + k] = left[k] + (float)(half && !(k & 1));
            for (int k = 0; k < 12; k++) shade[12 * half + k] = (int8_t)(k % 3 == round ? 1 : 0);
            float *own = color + 64 * half;
            own[0] = own[1] = own[2] = half ? 1.0f : 0.5f;
            // Round 1's have a restart, which leaves two triangles that make no quad's second half.
            const uint8_t strip[6] = {0, 1, 2, 3, 255, 255}, cut[6] = {0, 1, 2, 255, 1, 3};
            for (int k = 0; k < 6; k++) { uint8_t i = round == 1 ? cut[k] : strip[k]; index[8 * half + k] = i == 255 ? i : (uint8_t)(i + 4 * half); }
            glBindBufferRange(GL_UNIFORM_BUFFER, 1, uniforms, 256 * half, 16);
            glDrawElements(GL_TRIANGLE_STRIP, 6, GL_UNSIGNED_BYTE, (void *)(uintptr_t)(8 * half));
        }
        NO_ERROR();
        const int values[3] = {round == 0, round == 1, round == 2};
        pixel_is(2, 2, 128 * values[0], 128 * values[1], 128 * values[2], __LINE__);
        pixel_is(SIZE - 14, 2, 255 * values[0], 255 * values[1], 255 * values[2], __LINE__);
        const int cut = round == 1;
        pixel_is(SIZE / 2 - 2, SIZE - 2, cut ? 0 : 128 * values[0], 0, cut ? 0 : 128 * values[2], __LINE__);
        glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
        glFinish();
    }
    EXPECT(result[0] > SIZE * SIZE * 2 && result[0] <= SIZE * SIZE * 3);
    glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    // Calls that write a mapped buffer the GPU reads: the draw before keeps what it had, and the map shows the new.
    const float green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 1};
    GLuint filled = program_of(whole, NULL, NULL, NULL, painted, NULL);
    glUseProgram(filled);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glBindBufferRange(GL_UNIFORM_BUFFER, 1, uniforms, 0, 16);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, 16, green);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, SIZE / 2, SIZE);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 3);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, 16, blue);
    glScissor(SIZE / 2, 0, SIZE / 2, SIZE);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 3);
    glDisable(GL_SCISSOR_TEST);
    pixel_is(4, 4, 0, 255, 0, __LINE__);
    pixel_is(SIZE - 4, 4, 0, 0, 255, __LINE__);
    GLint value = 0;
    void *pointer = NULL;
    glGetBufferParameteriv(GL_UNIFORM_BUFFER, GL_BUFFER_MAPPED, &value);
    glGetBufferPointerv(GL_UNIFORM_BUFFER, GL_BUFFER_MAP_POINTER, &pointer);
    EXPECT(value == 1 && pointer == color);
    EXPECT(!glMapBufferRange(GL_UNIFORM_BUFFER, 0, 4, GL_MAP_WRITE_BIT));
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(glUnmapBuffer(GL_UNIFORM_BUFFER));
    glUnmapBuffer(GL_UNIFORM_BUFFER);
    ERROR_IS(GL_INVALID_OPERATION);
    // A map that does not persist keeps draws away.
    EXPECT(glMapBufferRange(GL_UNIFORM_BUFFER, 0, 4, GL_MAP_WRITE_BIT));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ERROR_IS(GL_INVALID_OPERATION);
    glUnmapBuffer(GL_UNIFORM_BUFFER);
    const GLuint all[5] = {uniforms, positions, bytes, indices, results};
    glDeleteBuffers(5, all);
    glDeleteProgram(program);
    glDeleteProgram(filled);
    NO_ERROR();
}

// The maps' counters of KHR-GL44.buffer_storage.map_persistent_draw: a geometry stage's, read after it raised them.
static void counted_quads(void) {
    GLuint counters, quads;
    volatile uint32_t *count = kept(GL_ATOMIC_COUNTER_BUFFER, 16, GL_MAP_READ_BIT | GL_MAP_WRITE_BIT, &counters);
    float *place = kept(GL_UNIFORM_BUFFER, 32, GL_MAP_WRITE_BIT, &quads);
    // (The host Vulkan target has no geometry stage yet.)
    const char *on = getenv("TEZHIP_GL_TARGET");
    if (on && !strcmp(on, "vulkan")) return;
    const float first[8] = {-0.5f, -0.5f, 1, 1, -0.75f, -0.75f, 1.5f, 1.5f};
    for (int k = 0; k < 8; k++) place[k] = first[k];
    count[0] = count[1] = 1;
    count[2] = count[3] = 0;
    GLuint program = program_of("#version 440 core\n"
        "out uint at;\n"
        "void main() { at = gl_VertexID; }", NULL, NULL, "#version 440 core\n"
        "layout(points) in;\n"
        "layout(triangle_strip, max_vertices = 4) out;\n"
        "struct Quad { vec2 position; vec2 size; };\n"
        "layout(std140, binding = 1) uniform Quads { Quad quad[2]; };\n"
        "layout(binding = 1) uniform atomic_uint value[2];\n"
        "layout(binding = 1) uniform atomic_uint hits[2];\n"
        "in uint at[];\n"
        "out float shade;\n"
        "void main() {\n"
        "    if (atomicCounterIncrement(hits[gl_PrimitiveIDIn]) == 0) atomicCounterIncrement(value[gl_PrimitiveIDIn]);\n"
        "    memoryBarrierAtomicCounter();\n"
        "    float own = float(atomicCounter(value[gl_PrimitiveIDIn])) / 255.0;\n"
        "    for (int k = 0; k < 4; k++) {\n"
        "        shade = own;\n"
        "        gl_Position = vec4(quad[at[0]].position + quad[at[0]].size * vec2(k >> 1, k & 1), 0, 1);\n"
        "        EmitVertex();\n"
        "    }\n"
        "}", "#version 440 core\n"
        "in float shade;\n"
        "out vec4 o;\n"
        "void main() { o = vec4(shade, 0, 0, 1); }", NULL);
    glUseProgram(program);
    glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 1, counters);
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, quads);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 2);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    uint8_t p[4];
    glReadPixels(SIZE / 2, SIZE / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    EXPECT(p[0] == 4 && count[0] == 2 && count[1] == 2);
    glDisable(GL_BLEND);
    glDeleteProgram(program);
    glDeleteBuffers(1, &counters);
    glDeleteBuffers(1, &quads);
    NO_ERROR();
}

static void many_binds(void) {
    GLuint buffers[3], textures[4], samplers[2];
    GLint value = 0, x[4];
    const float colors[3][64] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}};
    for (int k = 0; k < 3; k++) buffers[k] = buffer_of(GL_UNIFORM_BUFFER, 512, colors[k]);
    glBufferSubData(GL_UNIFORM_BUFFER, 256, 16, colors[0]);
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
    glBindBuffersBase(GL_UNIFORM_BUFFER, 0, 3, buffers);
    NO_ERROR();
    glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &value);
    EXPECT(value == 0);
    GLuint program = program_of(whole, NULL, NULL, NULL, painted, NULL);
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(4, 4, 0, 255, 0, __LINE__);
    // The middle one refused, which keeps what it had; the last a range.
    const GLuint next[3] = {0, 12345, buffers[2]};
    const GLintptr offsets[3] = {0, 0, 256};
    const GLsizeiptr sizes[3] = {16, 16, 16};
    glBindBuffersRange(GL_UNIFORM_BUFFER, 0, 3, next, offsets, sizes);
    ERROR_IS(GL_INVALID_OPERATION);
    glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 0, &value);
    EXPECT(value == 0);
    glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 1, &value);
    EXPECT(value == (GLint)buffers[1]);
    GLint64 start = 0;
    glGetInteger64i_v(GL_UNIFORM_BUFFER_START, 2, &start);
    EXPECT(start == 256);
    glBindBuffersRange(GL_UNIFORM_BUFFER, 1, 1, &buffers[2], &offsets[2], &sizes[2]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(4, 4, 255, 0, 0, __LINE__);
    const GLintptr odd = 3;
    glBindBuffersRange(GL_UNIFORM_BUFFER, 1, 1, buffers, &odd, sizes);
    ERROR_IS(GL_INVALID_VALUE);
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &value);
    glBindBuffersBase(GL_UNIFORM_BUFFER, (GLuint)value - 1, 2, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindBuffersBase(GL_ARRAY_BUFFER, 0, 1, buffers);
    ERROR_IS(GL_INVALID_ENUM);
    glBindBuffersBase(GL_UNIFORM_BUFFER, 0, 3, NULL);
    glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 2, &value);
    EXPECT(value == 0);
    NO_ERROR();
    // Textures of two kinds, and samplers over them.
    const uint8_t texels[2][8] = {{255, 0, 0, 255, 0, 0, 0, 255}, {0, 0, 255, 255, 0, 0, 0, 255}};
    glGenTextures(4, textures);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels[0]);
    nearest(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, textures[1]);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 2, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels[1]);
    nearest(GL_TEXTURE_2D_ARRAY);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    glGenSamplers(2, samplers);
    for (int k = 0; k < 2; k++) {
        glSamplerParameteri(samplers[k], GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glSamplerParameteri(samplers[k], GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glSamplerParameteri(samplers[k], GL_TEXTURE_WRAP_S, k ? GL_MIRROR_CLAMP_TO_EDGE : GL_CLAMP_TO_EDGE);
    }
    GLuint both = program_of(whole, NULL, NULL, NULL, "#version 440 core\n"
        "layout(binding = 3) uniform sampler2D a;\n"
        "layout(binding = 4) uniform sampler2DArray b;\n"
        "uniform float at;\n"
        "out vec4 o;\n"
        "void main() { o = texture(a, vec2(at, 0.5)) + texture(b, vec3(at, 0.5, 0)); }", NULL);
    glUseProgram(both);
    GLint at = glGetUniformLocation(both, "at");
    glBindTextures(3, 2, textures);
    NO_ERROR();
    glGetIntegeri_v(GL_TEXTURE_BINDING_2D_ARRAY, 4, &value);
    EXPECT(value == (GLint)textures[1]);
    glUniform1f(at, 0.25f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(4, 4, 255, 0, 255, __LINE__);
    // Left of the texture: its first texel clamped, and mirrored once (from 0 to -1; clamped beyond).
    glBindSamplers(3, 2, samplers);
    glGetIntegeri_v(GL_SAMPLER_BINDING, 4, &value);
    EXPECT(value == (GLint)samplers[1]);
    glUniform1f(at, -0.75f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(4, 4, 255, 0, 0, __LINE__);
    glUniform1f(at, -0.25f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(4, 4, 255, 0, 255, __LINE__);
    glUniform1f(at, -1.75f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(4, 4, 255, 0, 0, __LINE__);
    // A texture never bound is none; 0 lets go of every kind.
    const GLuint mixed[2] = {textures[3], 0};
    glBindTextures(3, 2, mixed);
    ERROR_IS(GL_INVALID_OPERATION);
    glGetIntegeri_v(GL_TEXTURE_BINDING_2D, 3, &value);
    EXPECT(value == (GLint)textures[0]);
    glGetIntegeri_v(GL_TEXTURE_BINDING_2D_ARRAY, 4, &value);
    EXPECT(value == 0);
    glBindTextures(3, 2, NULL);
    glBindSamplers(3, 2, NULL);
    NO_ERROR();
    // Images, in their textures' formats.
    glBindImageTextures(0, 2, textures);
    NO_ERROR();
    glGetIntegeri_v(GL_IMAGE_BINDING_FORMAT, 1, &value);
    EXPECT(value == GL_RGBA8);
    glGetIntegeri_v(GL_IMAGE_BINDING_ACCESS, 1, &value);
    EXPECT(value == GL_READ_WRITE);
    glGetIntegeri_v(GL_IMAGE_BINDING_LAYERED, 1, &value);
    EXPECT(value == 1);
    glBindImageTextures(0, 1, &textures[2]);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindImageTextures(0, 2, NULL);
    glGetIntegeri_v(GL_IMAGE_BINDING_NAME, 0, &value);
    EXPECT(value == 0);
    // Vertex buffers: one of two streams, then none.
    const float corner[6] = {-1, -1, 3, -1, -1, 3};
    const uint8_t shades[12] = {0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255};
    const GLuint arrays[2] = {buffer_of(GL_ARRAY_BUFFER, sizeof corner, corner), buffer_of(GL_ARRAY_BUFFER, sizeof shades, shades)};
    const GLintptr starts[2] = {0, 0};
    const GLsizei strides[2] = {8, 4}, wide[2] = {8, 1 << 20};
    GLuint drawn = program_of("#version 440 core\n"
        "layout(location = 0) in vec2 p;\n"
        "layout(location = 1) in vec4 s;\n"
        "out vec4 shade;\n"
        "void main() { shade = s; gl_Position = vec4(p, 0, 1); }", NULL, NULL, NULL, "#version 440 core\n"
        "in vec4 shade;\n"
        "out vec4 o;\n"
        "void main() { o = shade; }", NULL);
    glUseProgram(drawn);
    glVertexAttribFormat(0, 2, GL_FLOAT, GL_FALSE, 0);
    glVertexAttribFormat(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0);
    glVertexAttribBinding(0, 5);
    glVertexAttribBinding(1, 6);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glBindVertexBuffers(5, 2, arrays, starts, strides);
    NO_ERROR();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(4, 4, 0, 255, 0, __LINE__);
    glBindVertexBuffers(5, 2, arrays, starts, wide);
    ERROR_IS(GL_INVALID_VALUE);
    glBindVertexBuffers(5, 2, NULL, NULL, NULL);
    glGetIntegeri_v(GL_VERTEX_BINDING_STRIDE, 5, &value);
    glGetIntegeri_v(GL_VERTEX_BINDING_BUFFER, 6, x);
    EXPECT(value == 16 && x[0] == 0);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glVertexAttribBinding(0, 0);
    glVertexAttribBinding(1, 1);
    glDeleteBuffers(2, arrays);
    glDeleteBuffers(3, buffers);
    glDeleteTextures(4, textures);
    glDeleteSamplers(2, samplers);
    NO_ERROR();
}

// The texels of `target`'s bound level, whole.
static void texels_are(GLenum target, int level, int width, int height, int depth, const int *box, const uint8_t *in, const uint8_t *out, int line) {
    uint8_t *texels = malloc((size_t)(width * height * depth * 4));
    glGetTexImage(target, level, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    NO_ERROR();
    for (int z = 0; z < depth; z++) for (int y = 0; y < height; y++) for (int x = 0; x < width; x++) {
        const uint8_t *p = texels + 4 * ((z * height + y) * width + x);
        int inside = x >= box[0] && y >= box[1] && z >= box[2] && x < box[0] + box[3] && y < box[1] + box[4] && z < box[2] + box[5];
        const uint8_t *wanted = inside ? in : out;
        for (int k = 0; k < 4; k++) if (abs(p[k] - wanted[k]) > 1) {
            fprintf(stderr, "line %d: texel %d, %d, %d is %d %d %d %d\n", line, x, y, z, p[0], p[1], p[2], p[3]);
            exit(1);
        }
    }
    free(texels);
}

static void clears(void) {
    static const uint8_t black[4] = {0, 0, 0, 0}, some[4] = {10, 200, 30, 128}, other[4] = {90, 20, 250, 255};
    static const struct { GLenum target, format; int width, height, depth; } kinds[] = {
        {GL_TEXTURE_2D, GL_RGBA8, 9, 7, 1}, {GL_TEXTURE_2D, GL_SRGB8_ALPHA8, 9, 7, 1}, {GL_TEXTURE_3D, GL_RGBA8, 5, 6, 7},
        {GL_TEXTURE_2D_ARRAY, GL_RGBA16F, 5, 6, 7}, {GL_TEXTURE_2D, GL_RGB8, 9, 7, 1}, {GL_TEXTURE_1D_ARRAY, GL_RGBA8, 9, 7, 1}};
    for (int k = 0; k < (int)(sizeof kinds / sizeof kinds[0]); k++) for (int immutable = 0; immutable < 2; immutable++) {
        GLenum target = kinds[k].target;
        int w = kinds[k].width, h = kinds[k].height, d = kinds[k].depth, three = target == GL_TEXTURE_3D || target == GL_TEXTURE_2D_ARRAY;
        GLuint texture;
        glGenTextures(1, &texture);
        glBindTexture(target, texture);
        if (immutable) { if (three) glTexStorage3D(target, 2, kinds[k].format, w, h, d); else glTexStorage2D(target, 2, kinds[k].format, w, h); }
        else for (int level = 0; level < 2; level++) {
            if (three) glTexImage3D(target, level, (GLint)kinds[k].format, w >> level, h >> level, target == GL_TEXTURE_3D ? d >> level : d, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            else glTexImage2D(target, level, (GLint)kinds[k].format, w >> level, target == GL_TEXTURE_1D_ARRAY ? h : h >> level, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        }
        NO_ERROR();
        int opaque = kinds[k].format == GL_RGB8;
        uint8_t in[4], out[4];
        memcpy(in, other, 4);
        memcpy(out, some, 4);
        if (opaque) in[3] = out[3] = 255;
        int all[6] = {0, 0, 0, w, h, d}, part[6] = {2, 1, three ? 3 : 0, 3, 4, three ? 2 : 1};
        glClearTexImage(texture, 0, GL_RGBA, GL_UNSIGNED_BYTE, out);
        NO_ERROR();
        texels_are(target, 0, w, h, d, all, out, black, __LINE__);
        glClearTexSubImage(texture, 0, part[0], part[1], part[2], part[3], part[4], part[5], GL_RGBA, GL_UNSIGNED_BYTE, in);
        NO_ERROR();
        texels_are(target, 0, w, h, d, part, in, out, __LINE__);
        // Whole slices, and a higher level from no data.
        if (three) {
            int slices[6] = {0, 0, 2, w, h, 3};
            glClearTexImage(texture, 0, GL_RGBA, GL_UNSIGNED_BYTE, out);
            glClearTexSubImage(texture, 0, 0, 0, 2, w, h, 3, GL_RGBA, GL_UNSIGNED_BYTE, in);
            NO_ERROR();
            texels_are(target, 0, w, h, d, slices, in, out, __LINE__);
        }
        glClearTexImage(texture, 1, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        const uint8_t nothing[4] = {0, 0, 0, opaque ? 255 : 0};
        texels_are(target, 1, w >> 1, target == GL_TEXTURE_1D_ARRAY ? h : h >> 1, target == GL_TEXTURE_3D ? d >> 1 : d, all, nothing, nothing, __LINE__);
        glDeleteTextures(1, &texture);
    }
    // A cube map's faces, and packed, integer and depth-stencil texels.
    GLuint cube, whole_numbers, depths, compressed;
    glGenTextures(1, &cube);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
    for (GLenum f = 0; f < 6; f++) glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glClearTexImage(cube, 0, GL_RGBA, GL_UNSIGNED_BYTE, some);
    glClearTexSubImage(cube, 0, 1, 1, 2, 2, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, other);
    glClearTexSubImage(cube, 0, 0, 0, 5, 4, 4, 1, GL_RGBA, GL_UNSIGNED_BYTE, other);
    NO_ERROR();
    for (GLenum f = 0; f < 6; f++) {
        const int none[6] = {0}, part[6] = {1, 1, 0, 2, 2, 1}, all[6] = {0, 0, 0, 4, 4, 1};
        texels_are(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, 4, 4, 1, f == 5 ? all : f == 2 || f == 3 ? part : none, other, some, __LINE__);
    }
    glGenTextures(1, &whole_numbers);
    glBindTexture(GL_TEXTURE_2D, whole_numbers);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32UI, 3, 3);
    const uint32_t large[4] = {0xfffffff0u, 0x80000001u, 7, 0xffffffffu};
    uint32_t read[36];
    glClearTexImage(whole_numbers, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, large);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, read);
    NO_ERROR();
    for (int k = 0; k < 36; k++) EXPECT(read[k] == large[k % 4]);
    glClearTexImage(whole_numbers, 0, GL_RGBA, GL_UNSIGNED_BYTE, some);
    ERROR_IS(GL_INVALID_OPERATION);
    glGenTextures(1, &depths);
    glBindTexture(GL_TEXTURE_2D, depths);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH24_STENCIL8, 3, 3);
    const uint32_t deep = 0x80000000u | 0x5a, near_ = 0x40000000u | 0x11;
    glClearTexImage(depths, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, &deep);
    glClearTexSubImage(depths, 0, 1, 1, 0, 1, 1, 1, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, &near_);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, read);
    NO_ERROR();
    for (int k = 0; k < 9; k++) {
        uint32_t wanted = k == 4 ? near_ : deep;
        EXPECT((read[k] & 255) == (wanted & 255) && llabs((long long)(read[k] >> 8) - (long long)(wanted >> 8)) <= 1);
    }
    glClearTexImage(0, 0, GL_RGBA, GL_UNSIGNED_BYTE, some);
    ERROR_IS(GL_INVALID_OPERATION);
    glClearTexSubImage(cube, 0, 1, 1, 5, 2, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, some);
    ERROR_IS(GL_INVALID_OPERATION);
    glClearTexImage(cube, 1, GL_RGBA, GL_UNSIGNED_BYTE, some);
    ERROR_IS(GL_INVALID_OPERATION);
    glGenTextures(1, &compressed);
    glBindTexture(GL_TEXTURE_2D, compressed);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_COMPRESSED_RGBA8_ETC2_EAC, 8, 8);
    glClearTexImage(compressed, 0, GL_RGBA, GL_UNSIGNED_BYTE, some);
    ERROR_IS(GL_INVALID_OPERATION);
    const GLuint all[4] = {cube, whole_numbers, depths, compressed};
    glDeleteTextures(4, all);
    // A multisample texture's, whole and a part.
    GLuint many;
    glGenTextures(1, &many);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, many);
    glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, 8, 8, GL_TRUE);
    glClearTexImage(many, 0, GL_RGBA, GL_UNSIGNED_BYTE, some);
    glClearTexSubImage(many, 0, 2, 3, 0, 4, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, other);
    NO_ERROR();
    GLuint shown = program_of(whole, NULL, NULL, NULL, "#version 440 core\n"
        "uniform sampler2DMS t;\n"
        "out vec4 o;\n"
        "void main() { o = texelFetch(t, ivec2(gl_FragCoord.xy), 3); }", NULL);
    glUseProgram(shown);
    glViewport(0, 0, 8, 8);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glViewport(0, 0, SIZE, SIZE);
    pixel_is(2, 3, other[0], other[1], other[2], __LINE__);
    pixel_is(5, 4, other[0], other[1], other[2], __LINE__);
    pixel_is(6, 4, some[0], some[1], some[2], __LINE__);
    pixel_is(2, 5, some[0], some[1], some[2], __LINE__);
    glDeleteTextures(1, &many);
    glDeleteProgram(shown);
    NO_ERROR();
}

static void query_buffers(void) {
    GLuint query, buffer = buffer_of(GL_QUERY_BUFFER, 64, NULL), program = program_of(whole, NULL, NULL, NULL, painted, NULL);
    GLint value = 0;
    glGetIntegerv(GL_QUERY_BUFFER_BINDING, &value);
    EXPECT(value == (GLint)buffer);
    const uint32_t fill[16] = {7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};
    glBufferSubData(GL_QUERY_BUFFER, 0, 64, fill);
    glGenQueries(1, &query);
    glUseProgram(program);
    const float white[4] = {1, 1, 1, 1};
    GLuint paint = buffer_of(GL_UNIFORM_BUFFER, 16, white);
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, paint);
    glBeginQuery(GL_SAMPLES_PASSED, query);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEndQuery(GL_SAMPLES_PASSED);
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, (GLuint *)(uintptr_t)4);
    glGetQueryObjectui64v(query, GL_QUERY_RESULT, (GLuint64 *)(uintptr_t)16);
    glGetQueryObjectiv(query, GL_QUERY_RESULT_AVAILABLE, (GLint *)(uintptr_t)32);
    glGetQueryObjectuiv(query, GL_QUERY_RESULT_NO_WAIT, (GLuint *)(uintptr_t)40);
    NO_ERROR();
    glGetQueryObjectui64v(query, GL_QUERY_RESULT, (GLuint64 *)(uintptr_t)60);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindBuffer(GL_QUERY_BUFFER, 0);
    const uint32_t wanted[16] = {7, SIZE * SIZE, 7, 7, SIZE * SIZE, 0, 7, 7, 1, 7, SIZE * SIZE, 7, 7, 7, 7, 7};
    for (int k = 0; k < 16; k++) EXPECT(word_of(GL_COPY_READ_BUFFER, buffer, k) == wanted[k]);
    GLuint plain = 0;
    glGetQueryObjectuiv(query, GL_QUERY_RESULT_NO_WAIT, &plain);
    EXPECT(plain == SIZE * SIZE);
    glDeleteQueries(1, &query);
    glDeleteBuffers(1, &buffer);
    glDeleteBuffers(1, &paint);
    glDeleteProgram(program);
    NO_ERROR();
}

// Red and green of 11 bits and blue of 10, small floats: an array's and a constant's.
static void packed_floats(void) {
    // 0.5 and 1 in 5 bits of exponent (biased by 15) over 6 or 5 of mantissa; 0.75 has half of the mantissa set.
    const uint32_t half = 14 << 6, one = 15 << 6, three_quarters = (14 << 5) | 16;
    const uint32_t word = half | one << 11 | three_quarters << 22, words[4] = {word, word, word, word};
    GLuint buffer = buffer_of(GL_ARRAY_BUFFER, sizeof words, words), program = program_of("#version 440 core\n"
        "layout(location = 2) in vec4 s;\n"
        "out vec4 shade;\n"
        "void main() { shade = s; gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }", NULL, NULL, NULL, "#version 440 core\n"
        "in vec4 shade;\n"
        "out vec4 o;\n"
        "void main() { o = vec4(shade.rgb * shade.a, 1); }", NULL);
    glUseProgram(program);
    glVertexAttribPointer(2, 3, GL_UNSIGNED_INT_10F_11F_11F_REV, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(2);
    NO_ERROR();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(4, 4, 128, 255, 191, __LINE__);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_INT_10F_11F_11F_REV, GL_FALSE, 0, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glVertexAttribIPointer(2, 3, GL_UNSIGNED_INT_10F_11F_11F_REV, 0, 0);
    ERROR_IS(GL_INVALID_ENUM);
    glDisableVertexAttribArray(2);
    glClear(GL_COLOR_BUFFER_BIT);
    glVertexAttribP3ui(2, GL_UNSIGNED_INT_10F_11F_11F_REV, GL_FALSE, word);
    NO_ERROR();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(4, 4, 128, 255, 191, __LINE__);
    glDeleteBuffers(1, &buffer);
    glDeleteProgram(program);
    NO_ERROR();
}

static void stencils(void) {
    GLuint texture;
    uint8_t indices[16], read[16];
    float wide[16];
    for (int k = 0; k < 16; k++) { indices[k] = (uint8_t)(k * 16 + 3); wide[k] = indices[k]; }
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_STENCIL_INDEX8, 4, 4, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, indices);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    NO_ERROR();
    GLuint program = program_of(whole, NULL, NULL, NULL, "#version 440 core\n"
        "uniform usampler2D t;\n"
        "out vec4 o;\n"
        "void main() { o = vec4(float(texelFetch(t, ivec2(gl_FragCoord.xy) / 8, 0).r) / 255.0, 0, 0, 1); }", NULL);
    glUseProgram(program);
    for (int round = 0; round < 2; round++) {
        glDrawArrays(GL_TRIANGLES, 0, 3);
        for (int k = 0; k < 16; k++) pixel_is(8 * (k % 4) + 4, 8 * (k / 4) + 4, indices[k], 0, 0, __LINE__);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, read);
        NO_ERROR();
        EXPECT(!memcmp(read, indices, 16));
        // Again from floats.
        glTexImage2D(GL_TEXTURE_2D, 0, GL_STENCIL_INDEX8, 4, 4, 0, GL_STENCIL_INDEX, GL_FLOAT, wide);
        NO_ERROR();
    }
    const uint8_t mark = 0xa5;
    glClearTexImage(texture, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, &mark);
    glClearTexSubImage(texture, 0, 1, 1, 0, 2, 2, 1, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, indices);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, read);
    NO_ERROR();
    for (int k = 0; k < 16; k++) EXPECT(read[k] == (k == 5 || k == 6 || k == 9 || k == 10 ? indices[0] : mark));
    glTexImage2D(GL_TEXTURE_2D, 0, GL_STENCIL_INDEX8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glDeleteTextures(1, &texture);
    glDeleteProgram(program);
    NO_ERROR();
}
int main(int argc, char **argv) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 4, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glGetTexImage = (glGetTexImage_proc)eglGetProcAddress("glGetTexImage");
    EXPECT(glGetTexImage);
    glBufferStorage = (glBufferStorage_proc)eglGetProcAddress("glBufferStorage");
    EXPECT(glBufferStorage);
    glClearTexImage = (glClearTexImage_proc)eglGetProcAddress("glClearTexImage");
    EXPECT(glClearTexImage);
    glClearTexSubImage = (glClearTexSubImage_proc)eglGetProcAddress("glClearTexSubImage");
    EXPECT(glClearTexSubImage);
    glBindBuffersBase = (glBindBuffersBase_proc)eglGetProcAddress("glBindBuffersBase");
    EXPECT(glBindBuffersBase);
    glBindBuffersRange = (glBindBuffersRange_proc)eglGetProcAddress("glBindBuffersRange");
    EXPECT(glBindBuffersRange);
    glBindTextures = (glBindTextures_proc)eglGetProcAddress("glBindTextures");
    EXPECT(glBindTextures);
    glBindSamplers = (glBindSamplers_proc)eglGetProcAddress("glBindSamplers");
    EXPECT(glBindSamplers);
    glBindImageTextures = (glBindImageTextures_proc)eglGetProcAddress("glBindImageTextures");
    EXPECT(glBindImageTextures);
    glBindVertexBuffers = (glBindVertexBuffers_proc)eglGetProcAddress("glBindVertexBuffers");
    EXPECT(glBindVertexBuffers);
    glGetQueryObjectui64v = (glGetQueryObjectui64v_proc)eglGetProcAddress("glGetQueryObjectui64v");
    EXPECT(glGetQueryObjectui64v);
    glGetQueryObjectiv = (glGetQueryObjectiv_proc)eglGetProcAddress("glGetQueryObjectiv");
    EXPECT(glGetQueryObjectiv);
    glVertexAttribP3ui = (glVertexAttribP3ui_proc)eglGetProcAddress("glVertexAttribP3ui");
    EXPECT(glVertexAttribP3ui);
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, SIZE, SIZE);
    void (*const parts[])(void) = {storage, persistent, counted_quads, many_binds, clears, query_buffers, packed_floats, stencils};
    for (int k = 0; k < (int)(sizeof parts / sizeof parts[0]); k++) if (argc < 2 || atoi(argv[1]) == k) parts[k]();
    eglTerminate(display);
    puts("gl_core44: ok");
    return 0;
}
