// GL 4.6: transform feedback overflow and pipeline statistics queries, draw parameters, multi-draws counted
// by a buffer, votes and counter operations in GLSL 4.60, anisotropic filtering, clamped polygon offsets and contexts without
// errors.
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
PROC(void, glMultiDrawElementsBaseVertex, GLenum, const GLsizei *, GLenum, const void *const *, GLsizei, const GLint *);
PROC(void, glDrawArraysInstancedBaseInstance, GLenum, GLint, GLsizei, GLsizei, GLuint);
PROC(void, glMultiDrawElementsIndirect, GLenum, GLenum, const void *, GLsizei, GLsizei);
PROC(void, glMultiDrawArraysIndirectCount, GLenum, const void *, GLintptr, GLsizei, GLsizei);
PROC(void, glMultiDrawElementsIndirectCount, GLenum, GLenum, const void *, GLintptr, GLsizei, GLsizei);
PROC(void, glPolygonOffsetClamp, GLfloat, GLfloat, GLfloat);
PROC(void, glBeginQueryIndexed, GLenum, GLuint, GLuint);
PROC(void, glEndQueryIndexed, GLenum, GLuint);
PROC(void, glPrimitiveRestartIndex, GLuint);
PROC(void, glGetTextureImage, GLuint, GLint, GLenum, GLenum, GLsizei, void *);
#define GL_PARAMETER_BUFFER 0x80EE
#define GL_PARAMETER_BUFFER_BINDING 0x80EF
#define GL_POLYGON_OFFSET_CLAMP 0x8E1B
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
#define GL_TRANSFORM_FEEDBACK_OVERFLOW 0x82EC
#define GL_TRANSFORM_FEEDBACK_STREAM_OVERFLOW 0x82ED
#define GL_VERTICES_SUBMITTED 0x82EE
#define GL_PRIMITIVES_SUBMITTED 0x82EF
#define GL_VERTEX_SHADER_INVOCATIONS 0x82F0
#define GL_TESS_CONTROL_SHADER_PATCHES 0x82F1
#define GL_TESS_EVALUATION_SHADER_INVOCATIONS 0x82F2
#define GL_GEOMETRY_SHADER_PRIMITIVES_EMITTED 0x82F3
#define GL_FRAGMENT_SHADER_INVOCATIONS 0x82F4
#define GL_COMPUTE_SHADER_INVOCATIONS 0x82F5
#define GL_CLIPPING_INPUT_PRIMITIVES 0x82F6
#define GL_CLIPPING_OUTPUT_PRIMITIVES 0x82F7
#define GL_QUERY_COUNTER_BITS 0x8864
#define GL_PRIMITIVE_RESTART 0x8F9D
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
    if (captured) {
        // Names parted by spaces.
        char names[256];
        const char *list[8];
        int count = 0;
        snprintf(names, sizeof names, "%s", captured);
        for (char *name = strtok(names, " "); name && count < 8; name = strtok(NULL, " ")) list[count++] = name;
        glTransformFeedbackVaryings(program, count, list, GL_INTERLEAVED_ATTRIBS);
    }
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (!status) { fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    return program;
}

static GLuint result_of(GLuint query) {
    GLuint value = 77;
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &value);
    NO_ERROR();
    return value;
}

static void pixel_is(int x, int y, int r, int g, int b, int line) {
    uint8_t p[4];
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    if (abs(p[0] - r) > 1 || abs(p[1] - g) > 1 || abs(p[2] - b) > 1) {
        fprintf(stderr, "line %d: pixel %d, %d is %d %d %d, expected %d %d %d\n", line, x, y, p[0], p[1], p[2], r, g, b);
        exit(1);
    }
}

static const char *whole = "#version 460 core\n"
    "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }";

static GLint integer_of(GLenum name) {
    GLint value = -1;
    glGetIntegerv(name, &value);
    NO_ERROR();
    return value;
}


// A uniform buffer's words, for programs that write or read them.
static GLuint words_of(const void *data, GLsizeiptr size) {
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_COPY_WRITE_BUFFER, buffer);
    glBufferData(GL_COPY_WRITE_BUFFER, size, data, GL_DYNAMIC_COPY);
    return buffer;
}

// Overflow queries: each vertex stream's own, and any stream's, over captures paused and resumed.
static void overflows(void) {
    if (!metal) { puts("gl_core46: overflow of streams skipped: no geometry stage on host Vulkan"); return; }
    static const char *points = "#version 460 core\nvoid main() {}";
    static const char *streams = "#version 460 core\n"
        "layout(points) in; layout(points, max_vertices = 1) out;\n"
        "layout(stream = 0) out float a; layout(stream = 1) out float b; layout(stream = 2) out float c; layout(stream = 3) out float d;\n"
        "uniform uint stream;\n"
        "void main() {\n"
        "    if (stream == 0) { a = 1; EmitStreamVertex(0); }\n"
        "    if (stream == 1) { b = 2; EmitStreamVertex(1); }\n"
        "    if (stream == 2) { c = 3; EmitStreamVertex(2); }\n"
        "    if (stream == 3) { d = 4; EmitStreamVertex(3); }\n"
        "}";
    GLuint program = program_of(points, NULL, NULL, streams, NULL, "d gl_NextBuffer c gl_NextBuffer b gl_NextBuffer a");
    GLuint buffers[4], any, own[4], written[4];
    GLint stream = glGetUniformLocation(program, "stream");
    for (int k = 0; k < 4; k++) {
        buffers[k] = words_of(NULL, 40);
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, k, buffers[k]);
    }
    glGenQueries(1, &any);
    glGenQueries(4, own);
    glGenQueries(4, written);
    glUseProgram(program);
    glEnable(GL_RASTERIZER_DISCARD);
    // Ten points fit on each stream.
    static const struct { int counts[4], paused, overflow[4], fit[4]; } rounds[] = {
        {{8, 8, 8, 8}, 0, {0, 0, 0, 0}, {8, 8, 8, 8}}, {{11, 11, 11, 11}, 1, {0, 0, 0, 0}, {0, 0, 0, 0}},
        {{0, 3, 0, 3}, 0, {0, 1, 0, 1}, {0, 2, 0, 2}}, {{2, 0, 2, 0}, 0, {0, 0, 0, 0}, {2, 0, 2, 0}}, {{0, 0, 1, 1}, 0, {0, 0, 1, 1}, {0, 0, 0, 0}}};
    glBeginTransformFeedback(GL_POINTS);
    for (int r = 0; r < 5; r++) {
        if (rounds[r].paused) glPauseTransformFeedback();
        glBeginQuery(GL_TRANSFORM_FEEDBACK_OVERFLOW, any);
        for (int k = 0; k < 4; k++) {
            glBeginQueryIndexed(GL_TRANSFORM_FEEDBACK_STREAM_OVERFLOW, k, own[k]);
            glBeginQueryIndexed(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, k, written[k]);
        }
        for (int k = 0; k < 4; k++) {
            glUniform1ui(stream, k);
            glDrawArrays(GL_POINTS, 0, rounds[r].counts[k]);
        }
        glEndQuery(GL_TRANSFORM_FEEDBACK_OVERFLOW);
        for (int k = 0; k < 4; k++) {
            glEndQueryIndexed(GL_TRANSFORM_FEEDBACK_STREAM_OVERFLOW, k);
            glEndQueryIndexed(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, k);
        }
        NO_ERROR();
        if (rounds[r].paused) glResumeTransformFeedback();
        int some = 0;
        for (int k = 0; k < 4; k++) {
            GLuint lost = result_of(own[k]), fit = result_of(written[k]);
            if ((int)lost != rounds[r].overflow[k] || (int)fit != rounds[r].fit[k]) {
                fprintf(stderr, "round %d, stream %d: overflow %u, %u written\n", r, k, lost, fit);
                exit(1);
            }
            some |= rounds[r].overflow[k];
        }
        EXPECT((int)result_of(any) == some);
    }
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    // A vertex program's, the frontend's count, and conditional rendering by it.
    static const char *one = "#version 460 core\nout float a; void main() { a = gl_VertexID; gl_Position = vec4(0); }";
    GLuint plain = program_of(one, NULL, NULL, NULL, NULL, "a");
    glUseProgram(plain);
    glBeginTransformFeedback(GL_POINTS);
    glBeginQuery(GL_TRANSFORM_FEEDBACK_OVERFLOW, any);
    glDrawArrays(GL_POINTS, 0, 10);
    glEndQuery(GL_TRANSFORM_FEEDBACK_OVERFLOW);
    glBeginQueryIndexed(GL_TRANSFORM_FEEDBACK_STREAM_OVERFLOW, 0, own[0]);
    glDrawArrays(GL_POINTS, 0, 1);
    glEndQueryIndexed(GL_TRANSFORM_FEEDBACK_STREAM_OVERFLOW, 0);
    glEndTransformFeedback();
    EXPECT(result_of(any) == 0 && result_of(own[0]) == 1);
    glBeginQueryIndexed(GL_TRANSFORM_FEEDBACK_STREAM_OVERFLOW, 4, own[0]);
    ERROR_IS(GL_INVALID_VALUE);
    glDeleteQueries(1, &any);
    glDeleteQueries(4, own);
    NO_ERROR();
}

static const char *solid = "#version 460 core\nout vec4 color; void main() { color = vec4(0, 1, 0, 1); }";

// The pipeline statistics: what draws and dispatches submit, counted by the frontend, and a geometry stage's by the GPU.
static void statistics(void) {
    static const GLenum counted[9] = {GL_VERTICES_SUBMITTED, GL_PRIMITIVES_SUBMITTED, GL_VERTEX_SHADER_INVOCATIONS, GL_CLIPPING_INPUT_PRIMITIVES,
        GL_CLIPPING_OUTPUT_PRIMITIVES, GL_COMPUTE_SHADER_INVOCATIONS, GL_TESS_CONTROL_SHADER_PATCHES, GL_GEOMETRY_SHADER_INVOCATIONS,
        GL_GEOMETRY_SHADER_PRIMITIVES_EMITTED};
    GLuint queries[9];
    GLuint program = program_of(whole, NULL, NULL, NULL, solid, NULL);
    static const char *work = "#version 460 core\nlayout(local_size_x = 4, local_size_y = 2) in;\n"
        "layout(std430, binding = 0) buffer Out { uint total; };\nvoid main() { atomicAdd(total, 1u); }";
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER), dispatch = glCreateProgram();
    glShaderSource(shader, 1, &work, NULL);
    glCompileShader(shader);
    glAttachShader(dispatch, shader);
    glLinkProgram(dispatch);
    const GLuint zero = 0;
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, words_of(&zero, 4));
    glGenQueries(9, queries);
    static const uint16_t indices[] = {0, 1, 2, 0xffff, 2, 1, 0, 1, 0xffff, 1, 0};
    GLuint elements;
    glGenBuffers(1, &elements);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, elements);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices, GL_STATIC_DRAW);
    glClear(GL_COLOR_BUFFER_BIT);
    for (int k = 0; k < 9; k++) glBeginQuery(counted[k], queries[k]);
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 3);
    glEnable(GL_PRIMITIVE_RESTART);
    glPrimitiveRestartIndex(0xffff);
    // Restarts are neither vertices nor primitives: strips of 3, 4 and 2 vertices, 3 triangles.
    glDrawElements(GL_TRIANGLE_STRIP, 11, GL_UNSIGNED_SHORT, 0);
    glDisable(GL_PRIMITIVE_RESTART);
    glUseProgram(dispatch);
    glDispatchCompute(3, 1, 2);
    for (int k = 0; k < 9; k++) glEndQuery(counted[k]);
    NO_ERROR();
    pixel_is(1, 1, 0, 255, 0, __LINE__);
    const GLuint expected[9] = {3 + 12 + 9, 1 + 6 + 3, 3 + 12 + 9, 10, 10, 48, 0, 0, 0};
    for (int k = 0; k < 9; k++) {
        GLint bits = 0;
        glGetQueryiv(counted[k], GL_QUERY_COUNTER_BITS, &bits);
        GLuint value = result_of(queries[k]);
        if (value != expected[k] || bits == 0) { fprintf(stderr, "statistic %d: %u of %d bits, expected %u\n", k, value, bits, expected[k]); exit(1); }
    }
    // Counts this implementation has none of take no bits, and read 0.
    GLint bits = 9;
    glGetQueryiv(GL_FRAGMENT_SHADER_INVOCATIONS, GL_QUERY_COUNTER_BITS, &bits);
    EXPECT(bits == 0);
    glBeginQuery(GL_VERTICES_SUBMITTED, queries[0]);
    glBeginQuery(GL_VERTICES_SUBMITTED, queries[1]);
    ERROR_IS(GL_INVALID_OPERATION);
    glEndQuery(GL_VERTICES_SUBMITTED);
    if (metal) {
        static const char *points = "#version 460 core\nvoid main() {}";
        static const char *two = "#version 460 core\nlayout(points, invocations = 2) in; layout(triangle_strip, max_vertices = 5) out;\n"
            "void main() { for (int i = 0; i < 5; i++) { gl_Position = vec4(i & 1, i >> 1, 0, 1); EmitVertex(); } }";
        GLuint geometry = program_of(points, NULL, NULL, two, solid, NULL);
        glUseProgram(geometry);
        for (int k = 3; k < 9; k++) if (k != 5) glBeginQuery(counted[k], queries[k]);
        glDrawArrays(GL_POINTS, 0, 7);
        for (int k = 3; k < 9; k++) if (k != 5) glEndQuery(counted[k]);
        NO_ERROR();
        EXPECT(result_of(queries[3]) == 42 && result_of(queries[7]) == 14 && result_of(queries[8]) == 42);
    }
    glDeleteQueries(9, queries);
    NO_ERROR();
}

typedef struct { GLuint count, instances, first; GLint base_vertex; GLuint base_instance; } Elements;
typedef struct { GLuint count, instances, first, base_instance; } Arrays;

// Each draw writes a column of pixels: draw d's instance i at column 8 d + i, its draw parameters its color.
static const char *columns = "#version 460 core\n"
    "flat out vec4 told;\n"
    "void main() {\n"
    "    int column = gl_DrawID * 8 + gl_InstanceID;\n"
    "    int corner = gl_VertexID - gl_BaseVertex;\n"
    "    vec2 at = vec2(column + (corner & 1), (corner >> 1) * 32) / 16.0 - 1.0;\n"
    "    gl_Position = vec4(at, 0, 1);\n"
    "    told = vec4(gl_BaseVertex, gl_BaseInstance, gl_DrawID * 10, 255) / 255.0;\n"
    "}";
static const char *tell = "#version 460 core\nflat in vec4 told; out vec4 color; void main() { color = told; }";

// gl_BaseVertex, gl_BaseInstance and gl_DrawID, by every way to draw, and draws counted by a buffer.
static void parameters(void) {
    GLuint program = program_of(columns, NULL, NULL, NULL, tell, NULL);
    glUseProgram(program);
    static const uint16_t indices[] = {0, 1, 2, 3, 0, 1, 2, 3};
    GLuint elements;
    glGenBuffers(1, &elements);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, elements);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices, GL_STATIC_DRAW);
    glClearColor(1, 1, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArraysInstancedBaseInstance(GL_TRIANGLE_STRIP, 0, 4, 2, 5);
    pixel_is(0, 9, 0, 5, 0, __LINE__);
    pixel_is(1, 9, 0, 5, 0, __LINE__);
    pixel_is(2, 9, 255, 255, 255, __LINE__);
    const GLsizei counts[3] = {4, 4, 4};
    const void *offsets[3] = {0, (void *)8, 0};
    const GLint bases[3] = {3, 0, 9};
    glClear(GL_COLOR_BUFFER_BIT);
    glMultiDrawElementsBaseVertex(GL_TRIANGLE_STRIP, counts, GL_UNSIGNED_SHORT, offsets, 3, bases);
    pixel_is(0, 9, 3, 0, 0, __LINE__);
    pixel_is(8, 9, 0, 0, 10, __LINE__);
    pixel_is(16, 9, 9, 0, 20, __LINE__);
    pixel_is(24, 9, 255, 255, 255, __LINE__);
    const Elements draws[4] = {{4, 1, 0, 7, 1}, {4, 2, 4, 0, 2}, {4, 1, 0, 11, 3}, {4, 1, 0, 0, 4}};
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, words_of(draws, sizeof draws));
    glClear(GL_COLOR_BUFFER_BIT);
    glMultiDrawElementsIndirect(GL_TRIANGLE_STRIP, GL_UNSIGNED_SHORT, 0, 4, 0);
    pixel_is(0, 9, 7, 1, 0, __LINE__);
    pixel_is(9, 9, 0, 2, 10, __LINE__);
    pixel_is(16, 9, 11, 3, 20, __LINE__);
    pixel_is(24, 9, 0, 4, 30, __LINE__);
    // The count comes from the parameter buffer, at most `maxdrawcount`; here one a compute shader wrote.
    static const char *writes = "#version 460 core\nlayout(local_size_x = 1) in;\n"
        "layout(std430, binding = 0) buffer Out { uint counts[2]; };\nvoid main() { counts[1] = 2u; }";
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER), dispatch = glCreateProgram();
    glShaderSource(shader, 1, &writes, NULL);
    glCompileShader(shader);
    glAttachShader(dispatch, shader);
    glLinkProgram(dispatch);
    const GLuint start[2] = {9, 9};
    GLuint parameter = words_of(start, 8);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, parameter);
    glUseProgram(dispatch);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_COMMAND_BARRIER_BIT);
    glUseProgram(program);
    glBindBuffer(GL_PARAMETER_BUFFER, parameter);
    EXPECT(integer_of(GL_PARAMETER_BUFFER_BINDING) == (GLint)parameter);
    glClear(GL_COLOR_BUFFER_BIT);
    glMultiDrawElementsIndirectCount(GL_TRIANGLE_STRIP, GL_UNSIGNED_SHORT, 0, 4, 4, 0);
    pixel_is(0, 9, 7, 1, 0, __LINE__);
    pixel_is(9, 9, 0, 2, 10, __LINE__);
    pixel_is(16, 9, 255, 255, 255, __LINE__);
    const Arrays arrays[3] = {{4, 1, 0, 6}, {4, 1, 0, 7}, {4, 1, 0, 8}};
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, words_of(arrays, sizeof arrays));
    glClear(GL_COLOR_BUFFER_BIT);
    glMultiDrawArraysIndirectCount(GL_TRIANGLE_STRIP, 0, 0, 3, 0);
    pixel_is(0, 9, 0, 6, 0, __LINE__);
    pixel_is(16, 9, 0, 8, 20, __LINE__);
    NO_ERROR();
    glMultiDrawArraysIndirectCount(GL_TRIANGLE_STRIP, 0, 2, 3, 0);
    ERROR_IS(GL_INVALID_VALUE);
    glMultiDrawArraysIndirectCount(GL_TRIANGLE_STRIP, 0, 8, 3, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindBuffer(GL_PARAMETER_BUFFER, 0);
    glMultiDrawArraysIndirectCount(GL_TRIANGLE_STRIP, 0, 0, 3, 0);
    ERROR_IS(GL_INVALID_OPERATION);
}

// GLSL 4.60: votes over a group, counters' operations, and semicolons that declare nothing.
static void language(void) {
    static const char *work = "#version 460 core\n;\nlayout(local_size_x = 8) in;;\n"
        "layout(binding = 0, offset = 0) uniform atomic_uint a;\nlayout(binding = 0, offset = 4) uniform atomic_uint b[2];\n"
        "layout(std430, binding = 0) buffer Out { uint votes[4]; uint was[4]; };\n;\n"
        "void main() {\n"
        "    uint i = gl_LocalInvocationIndex;\n"
        "    if (anyInvocation(i == 3u)) atomicAdd(votes[0], 1u);\n"
        "    if (allInvocations(i < 8u)) atomicAdd(votes[1], 1u);\n"
        "    if (allInvocationsEqual(gl_WorkGroupID.x == 0u)) atomicAdd(votes[2], 1u);\n"
        "    if (anyInvocation(i == 9u)) atomicAdd(votes[3], 1u);\n"
        "    atomicCounterAdd(a, i);\n"
        "    atomicCounterMax(b[0], i);\n"
        "    atomicCounterOr(b[1], 1u << i);\n"
        "    if (i == 0u && gl_WorkGroupID.x == 0u) { was[0] = atomicCounterExchange(b[1], 0u) & 1u; }\n"
        "};";
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER), program = glCreateProgram();
    GLint status = 0;
    char log[2048] = "";
    glShaderSource(shader, 1, &work, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    glGetShaderInfoLog(shader, sizeof log, NULL, log);
    if (!status) { fprintf(stderr, "compile failed:\n%s\n", log); exit(1); }
    glAttachShader(program, shader);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (!status) { fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    const GLuint counters[3] = {100, 2, 0}, zeros[8] = {0};
    GLuint counted = words_of(counters, 12), out = words_of(zeros, 32), back[8];
    glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 0, counted);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, out);
    glUseProgram(program);
    glDispatchCompute(2, 1, 1);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    glBindBuffer(GL_COPY_READ_BUFFER, out);
    memcpy(back, glMapBufferRange(GL_COPY_READ_BUFFER, 0, 32, GL_MAP_READ_BIT), 32);
    glUnmapBuffer(GL_COPY_READ_BUFFER);
    NO_ERROR();
    // (A subgroup may be smaller than the workgroup: some of it at least votes yes for one invocation.)
    if (!(back[0] >= 1 && back[0] <= 16 && back[1] == 16 && back[2] == 16 && back[3] == 0 && back[4] == 1)) {
        fprintf(stderr, "votes %u %u %u %u, exchanged %u\n", back[0], back[1], back[2], back[3], back[4]);
        exit(1);
    }
    glBindBuffer(GL_COPY_READ_BUFFER, counted);
    memcpy(back, glMapBufferRange(GL_COPY_READ_BUFFER, 0, 12, GL_MAP_READ_BIT), 12);
    glUnmapBuffer(GL_COPY_READ_BUFFER);
    EXPECT(back[0] == 100 + 56 && back[1] == 7);
    // The ARB forms, under their extensions in an earlier language.
    program_of("#version 450 core\n#extension GL_ARB_shader_draw_parameters : require\n#extension GL_ARB_shader_group_vote : require\n"
        "void main() { gl_Position = vec4(gl_BaseVertexARB + gl_BaseInstanceARB, gl_DrawIDARB, anyInvocationARB(true) ? 1 : 0, 1); }",
        NULL, NULL, NULL, solid, NULL);
}

// Anisotropic filtering: a floor seen nearly edge on keeps the detail along the edge that a trilinear filter blurs.
static void anisotropy(void) {
    GLfloat most = 0, value = 0;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &most);
    EXPECT(most >= 2);
    static uint8_t texels[256 * 256];
    for (int y = 0; y < 256; y++) for (int x = 0; x < 256; x++) texels[y * 256 + x] = x & 16 ? 255 : 0;
    GLuint texture, sampler;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 9, GL_R8, 256, 256);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 256, GL_RED, GL_UNSIGNED_BYTE, texels);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, &value);
    EXPECT(value == 1);
    // Across, 4 texels to a pixel, of stripes 16 wide; along, 64.
    static const char *floor_ = "#version 460 core\nuniform sampler2D s; out vec4 color;\n"
        "void main() { color = vec4(texture(s, gl_FragCoord.xy * vec2(4.0, 64.0) / 256.0).r); }";
    GLuint program = program_of(whole, NULL, NULL, NULL, floor_, NULL);
    glUseProgram(program);
    uint8_t row[2][SIZE * 4];
    for (int k = 0; k < 2; k++) {
        if (k) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, 16.0f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(0, 8, SIZE, 1, GL_RGBA, GL_UNSIGNED_BYTE, row[k]);
    }
    int low[2] = {255, 255}, high[2] = {0, 0};
    for (int k = 0; k < 2; k++) for (int x = 0; x < SIZE; x++) {
        if (row[k][x * 4] < low[k]) low[k] = row[k][x * 4];
        if (row[k][x * 4] > high[k]) high[k] = row[k][x * 4];
    }
    if (high[0] - low[0] > 64 || high[1] - low[1] < 200) {
        fprintf(stderr, "stripes from %d to %d without, %d to %d with anisotropic filtering\n", low[0], high[0], low[1], high[1]);
        exit(1);
    }
    glGenSamplers(1, &sampler);
    glSamplerParameterf(sampler, GL_TEXTURE_MAX_ANISOTROPY, 2.5f);
    glGetSamplerParameterfv(sampler, GL_TEXTURE_MAX_ANISOTROPY, &value);
    EXPECT(value == 2.5f);
    NO_ERROR();
    glSamplerParameterf(sampler, GL_TEXTURE_MAX_ANISOTROPY, 0.5f);
    ERROR_IS(GL_INVALID_VALUE);
}

// glPolygonOffsetClamp: a steep triangle's offset held to the clamp, seen in the depth it writes.
static void offset_clamp(void) {
    GLuint depth, target, color;
    glGenFramebuffers(1, &target);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, SIZE, SIZE);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glGenTextures(1, &depth);
    glBindTexture(GL_TEXTURE_2D, depth);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F, SIZE, SIZE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    static const char *slope = "#version 460 core\n"
        "void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0; gl_Position = vec4(p, p.x * 0.5, 1); }";
    glUseProgram(program_of(slope, NULL, NULL, NULL, solid, NULL));
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glEnable(GL_POLYGON_OFFSET_FILL);
    float seen[3];
    static float back[SIZE * SIZE];
    for (int k = 0; k < 3; k++) {
        // The slope is 1/64 a pixel: 8 of it are 0.125, held to 0.0625.
        if (k == 0) glPolygonOffset(0, 0);
        if (k == 1) glPolygonOffsetClamp(8, 0, 0.0625f);
        if (k == 2) glPolygonOffset(8, 0);
        glClear(GL_DEPTH_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glGetTextureImage(depth, 0, GL_DEPTH_COMPONENT, GL_FLOAT, sizeof back, back);
        seen[k] = back[8 * SIZE + 8];
        GLfloat clamp = -1;
        glGetFloatv(GL_POLYGON_OFFSET_CLAMP, &clamp);
        EXPECT(clamp == (k == 1 ? 0.0625f : 0));
    }
    NO_ERROR();
    float held = seen[1] - seen[0], free_ = seen[2] - seen[0];
    if (held < 0.062f || held > 0.063f || free_ < 0.12f || free_ > 0.13f) { fprintf(stderr, "offsets %f held, %f not\n", held, free_); exit(1); }
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// A context asked for without errors reports none but GL_OUT_OF_MEMORY's, and says so.
static void errorless(void) {
    EGLDisplay display = eglGetCurrentDisplay();
    EGLContext before = eglGetCurrentContext();
    EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
    EXPECT(strstr(eglQueryString(display, EGL_EXTENSIONS), "EGL_KHR_create_context_no_error"));
    EGLint id = 0, found = 0;
    EGLConfig config;
    eglQueryContext(display, before, EGL_CONFIG_ID, &id);
    const EGLint same[] = {EGL_CONFIG_ID, id, EGL_NONE};
    EXPECT(eglChooseConfig(display, same, &config, 1, &found) && found == 1);
    const EGLint wanted[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 6, EGL_CONTEXT_OPENGL_NO_ERROR_KHR, EGL_TRUE, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, wanted);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glEnable(0x1234);
    glBindTexture(0x1234, 9);
    NO_ERROR();
    EXPECT(integer_of(GL_CONTEXT_FLAGS) & 8);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    pixel_is(3, 3, 255, 0, 0, __LINE__);
    EXPECT(eglMakeCurrent(display, surface, surface, before) && eglDestroyContext(display, context));
    // Debugging and no errors do not go together.
    const EGLint both[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_OPENGL_NO_ERROR_KHR, EGL_TRUE, EGL_CONTEXT_FLAGS_KHR, EGL_CONTEXT_OPENGL_DEBUG_BIT_KHR, EGL_NONE};
    EXPECT(eglCreateContext(display, config, EGL_NO_CONTEXT, both) == EGL_NO_CONTEXT && eglGetError() == EGL_BAD_MATCH);
    glEnable(0x1234);
    ERROR_IS(GL_INVALID_ENUM);
}
int main(int argc, char **argv) {
    const char *target = getenv("TEZHIP_GL_TARGET");
    metal = !(target && strcmp(target, "vulkan") == 0);
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 6, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glMultiDrawElementsBaseVertex = (glMultiDrawElementsBaseVertex_proc)eglGetProcAddress("glMultiDrawElementsBaseVertex");
    EXPECT(glMultiDrawElementsBaseVertex);
    glDrawArraysInstancedBaseInstance = (glDrawArraysInstancedBaseInstance_proc)eglGetProcAddress("glDrawArraysInstancedBaseInstance");
    EXPECT(glDrawArraysInstancedBaseInstance);
    glMultiDrawElementsIndirect = (glMultiDrawElementsIndirect_proc)eglGetProcAddress("glMultiDrawElementsIndirect");
    EXPECT(glMultiDrawElementsIndirect);
    glMultiDrawArraysIndirectCount = (glMultiDrawArraysIndirectCount_proc)eglGetProcAddress("glMultiDrawArraysIndirectCount");
    EXPECT(glMultiDrawArraysIndirectCount);
    glMultiDrawElementsIndirectCount = (glMultiDrawElementsIndirectCount_proc)eglGetProcAddress("glMultiDrawElementsIndirectCount");
    EXPECT(glMultiDrawElementsIndirectCount);
    glPolygonOffsetClamp = (glPolygonOffsetClamp_proc)eglGetProcAddress("glPolygonOffsetClamp");
    EXPECT(glPolygonOffsetClamp);
    glBeginQueryIndexed = (glBeginQueryIndexed_proc)eglGetProcAddress("glBeginQueryIndexed");
    EXPECT(glBeginQueryIndexed);
    glEndQueryIndexed = (glEndQueryIndexed_proc)eglGetProcAddress("glEndQueryIndexed");
    EXPECT(glEndQueryIndexed);
    glPrimitiveRestartIndex = (glPrimitiveRestartIndex_proc)eglGetProcAddress("glPrimitiveRestartIndex");
    EXPECT(glPrimitiveRestartIndex);
    glGetTextureImage = (glGetTextureImage_proc)eglGetProcAddress("glGetTextureImage");
    EXPECT(glGetTextureImage);
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, SIZE, SIZE);
    void (*const parts[])(void) = {overflows, statistics, parameters, language, anisotropy, offset_clamp, errorless};
    for (int k = 0; k < (int)(sizeof parts / sizeof parts[0]); k++) if (argc < 2 || atoi(argv[1]) == k) parts[k]();
    eglTerminate(display);
    puts("gl_core46: ok");
    return 0;
}
