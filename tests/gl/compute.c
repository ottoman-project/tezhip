// Tezhip's compute programs in an ES 3.1 context, each result read back through a mapping and checked
// against values computed here: storage blocks (std430, a runtime-sized array and its length, a range at an offset),
// shared memory and barriers, atomic counters, uniforms pushed and in a buffer at declared locations, a uniform block and a
// texture at declared bindings, dispatches that read what earlier ones wrote, an indirect dispatch whose counts a dispatch
// wrote, host writes between dispatches, a draw reading vertices a dispatch wrote; draws whose stages read and write storage
// and count, one reading what another in its pass wrote after a barrier, and a dispatch what draws wrote; the limits, bindings and errors.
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

// ES 3.1's commands, found as an application finds them (unfinished: eglGetProcAddress gives them to harnesses alone).
static PFNGLDISPATCHCOMPUTEPROC dispatch;
static PFNGLDISPATCHCOMPUTEINDIRECTPROC dispatch_indirect;
static PFNGLMEMORYBARRIERPROC barrier;

static GLuint program_of(int count, const GLenum *stages, const char **texts) {
    GLuint program = glCreateProgram();
    for (int k = 0; k < count; k++) {
        GLuint shader = glCreateShader(stages[k]);
        NO_ERROR();
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        GLint type = 0;
        glGetShaderiv(shader, GL_SHADER_TYPE, &type);
        EXPECT(type == (GLint)stages[k]);
        glDeleteShader(shader);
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
    NO_ERROR();
    return program;
}

static GLuint compute_of(const char *text) {
    GLenum stage = GL_COMPUTE_SHADER;
    return program_of(1, &stage, &text);
}

static GLuint buffer_of(GLsizeiptr bytes, const void *data) {
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, bytes, data, GL_DYNAMIC_COPY);
    NO_ERROR();
    return buffer;
}

static void check(GLuint buffer, GLintptr offset, int count, const uint32_t *wanted, int line) {
    glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    const uint32_t *got = glMapBufferRange(GL_COPY_READ_BUFFER, offset, count * 4, GL_MAP_READ_BIT);
    if (!got) { fprintf(stderr, "line %d: no mapping (0x%x)\n", line, glGetError()); exit(1); }
    for (int i = 0; i < count; i++)
        if (got[i] != wanted[i]) { fprintf(stderr, "line %d: word %d: %08x, expected %08x\n", line, i, got[i], wanted[i]); exit(1); }
    glUnmapBuffer(GL_COPY_READ_BUFFER);
    NO_ERROR();
}
#define CHECK(buffer, offset, count, wanted) check(buffer, offset, count, wanted, __LINE__)

static const char *fill =
    "#version 310 es\n"
    "layout(local_size_x = 8) in;\n"
    "layout(location = 5) uniform uint scale;\n"
    "layout(std430, binding = 2) buffer Out { uint total; uint words[]; };\n"
    "void main() {\n"
    "    uint i = gl_GlobalInvocationID.x;\n"
    "    if (i < uint(words.length())) words[i] = i * scale + gl_WorkGroupID.x;\n"
    "    if (i == 0u) total = uint(words.length());\n"
    "}\n";
static const char *twice =
    "#version 310 es\n"
    "layout(local_size_x = 4) in;\n"
    "layout(std430, binding = 2) buffer Out { uint total; uint words[]; };\n"
    "void main() { words[gl_GlobalInvocationID.x] *= 2u; }\n";
// Each workgroup sums its invocations through shared memory, and counts them twice: a counter, and an atomic.
static const char *gather =
    "#version 310 es\n"
    "layout(local_size_x = 16, local_size_y = 2) in;\n"
    "layout(binding = 1, offset = 4) uniform atomic_uint counter;\n"
    "layout(std430, binding = 0) buffer Sums { uint count; uint sums[4]; };\n"
    "shared uint parts[32];\n"
    "void main() {\n"
    "    parts[gl_LocalInvocationIndex] = gl_LocalInvocationIndex + gl_WorkGroupID.x;\n"
    "    barrier();\n"
    "    if (gl_LocalInvocationIndex == 0u) {\n"
    "        uint sum = 0u;\n"
    "        for (int i = 0; i < 32; i++) sum += parts[i];\n"
    "        sums[gl_WorkGroupID.x] = sum;\n"
    "    }\n"
    "    atomicAdd(count, 1u);\n"
    "    atomicCounterIncrement(counter);\n"
    "}\n";
// A uniform array past the pushed uniforms, a uniform block and a texture.
static const char *reads =
    "#version 310 es\n"
    "layout(local_size_x = 1) in;\n"
    "layout(location = 3) uniform uvec4 table[20];\n"
    "layout(std140, binding = 3) uniform Given { uvec4 given; };\n"
    "layout(binding = 2) uniform highp usampler2D image;\n"
    "layout(std430, binding = 0) writeonly buffer Out { uvec4 words[]; };\n"
    "void main() {\n"
    "    uint i = gl_WorkGroupID.x;\n"
    "    words[i] = table[i] + given + texelFetch(image, ivec2(int(i) & 1, int(i) >> 1 & 1), 0);\n"
    "}\n";
static const char *counts =
    "#version 310 es\n"
    "layout(local_size_x = 1) in;\n"
    "layout(std430, binding = 0) buffer Out { uint words[]; };\n"
    "void main() { words[1] = 3u; words[2] = 1u; words[3] = 1u; }\n";
static const char *vertices =
    "#version 310 es\n"
    "layout(local_size_x = 4) in;\n"
    "layout(std430, binding = 0) writeonly buffer Out { vec2 at[]; };\n"
    "void main() { uint i = gl_LocalInvocationIndex; at[i] = vec2(float(i & 1u), float(i >> 1)) * 2.0 - 1.0; }\n";

// Both stages of a draw: vertices from a block, each noting itself; fragments counted, and marked by pixel on what is there.
static const char *storing_vertex =
    "#version 310 es\n"
    "layout(std430, binding = 4) readonly buffer Corners { vec2 corners[4]; };\n"
    "layout(std430, binding = 5) buffer Seen { uint seen[4]; uint base; };\n"
    "void main() { seen[gl_VertexID] = base + uint(gl_VertexID); gl_Position = vec4(corners[gl_VertexID], 0.0, 1.0); }\n";
static const char *storing_fragment =
    "#version 310 es\n"
    "precision highp float;\n"
    "layout(binding = 2) uniform atomic_uint fragments;\n"
    "layout(std430, binding = 6) buffer Marks { uint marks[16]; };\n"
    "layout(location = 0) uniform uint add;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    uint at = uint(gl_FragCoord.y) * 4u + uint(gl_FragCoord.x);\n"
    "    marks[at] = marks[at] * 3u + add + at;\n"
    "    atomicCounterIncrement(fragments);\n"
    "    color = vec4(float(marks[at]) / 255.0, 0.0, 0.0, 1.0);\n"
    "}\n";
static const char *more =
    "#version 310 es\n"
    "layout(local_size_x = 16) in;\n"
    "layout(std430, binding = 6) buffer Marks { uint marks[16]; };\n"
    "void main() { marks[gl_LocalInvocationIndex] += 100u; }\n";

// Each invocation its own component of shared vectors, a matrix and structures, by variable index (a compiler that writes the
// whole vector back loses the others'), and a structure without a name.
static void shared_components(void) {
    GLuint program = compute_of("#version 310 es\nlayout(local_size_x = 4, local_size_y = 4) in;\n"
        "layout(std430, binding = 0) buffer B { float o[]; };\n"
        "shared vec4 v[4]; shared mat4 m; shared struct { ivec4 n; float f[4]; } s[4];\n"
        "void main() { uvec2 p = gl_LocalInvocationID.xy; float x = float(gl_LocalInvocationIndex + 16u * gl_WorkGroupID.x);\n"
        "  v[p.y][p.x] = x; m[p.y][p.x] = -x; s[p.y].n[p.x] = int(x) + 1; s[p.y].f[p.x] = x + 0.5;\n"
        "  memoryBarrierShared(); barrier();\n"
        "  uvec2 q = 3u - p; uint at = 4u * (16u * gl_WorkGroupID.x + 4u * q.y + q.x);\n"
        "  o[at] = v[q.y][q.x]; o[at + 1u] = m[q.y][q.x]; o[at + 2u] = float(s[q.y].n[q.x]); o[at + 3u] = s[q.y].f[q.x]; }\n");
    enum { GROUPS = 256 };
    static float wanted[GROUPS * 64];
    for (int k = 0; k < GROUPS * 16; k++) {
        const float x = (float)k, four[4] = {x, -x, x + 1, x + 0.5f};
        memcpy(&wanted[4 * k], four, sizeof four);
    }
    wanted[1] = -0.0f;
    GLuint out = buffer_of(sizeof wanted, NULL);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, out);
    glUseProgram(program);
    dispatch(GROUPS, 1, 1);
    check(out, 0, GROUPS * 64, (const uint32_t *)wanted, __LINE__);
    glDeleteBuffers(1, &out);
    glDeleteProgram(program);
}

// Atomics whose operands are elements of std140 arrays (16 bytes apart), on a block's words and a shared variable.
static void padded_operands(void) {
    GLuint program = compute_of("#version 310 es\nlayout(local_size_x = 8) in;\n"
        "layout(std140, binding = 0) buffer B { uint values[8]; uint sum; uint most; uint swapped; uint shared_sum; };\n"
        "shared uint s;\n"
        "void main() { uint i = gl_LocalInvocationIndex; if (i == 0u) s = 5u; memoryBarrierShared(); barrier();\n"
        "  atomicAdd(sum, values[i]); atomicMax(most, values[i]); atomicAdd(s, values[i]);\n"
        "  if (i == 3u) atomicCompSwap(swapped, values[0], values[i]);\n"
        "  memoryBarrierShared(); barrier(); if (i == 0u) shared_sum = s; }\n");
    uint32_t words[36] = {0}, wanted[36];
    for (uint32_t k = 0; k < 8; k++) words[4 * k] = 10 + k * k;
    words[34] = 10;
    memcpy(wanted, words, sizeof wanted);
    wanted[32] = 220; wanted[33] = 59; wanted[34] = 19; wanted[35] = 225;
    GLuint out = buffer_of(sizeof words, words);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, out);
    glUseProgram(program);
    dispatch(1, 1, 1);
    check(out, 0, 36, wanted, __LINE__);
    glDeleteBuffers(1, &out);
    glDeleteProgram(program);
}

// Default blocks past 4 KiB (std140 gives each element of a float array 16 bytes, and GL's limits count one component) in a
// dispatch and in a draw, their values changed between draws; uniforms without locations placed apart from the declared ones, used
// or not.
static void large_blocks(void) {
    GLuint compute = compute_of("#version 310 es\nlayout(local_size_x = 1000) in;\nlayout(std430, binding = 0) buffer B { float o[]; };\n"
        "layout(location = 0) uniform float unused; layout(location = 2) uniform vec3 unused_too[2];\n"
        "uniform float a[1000]; uniform float scale;\n"
        "void main() { o[gl_LocalInvocationIndex] = a[gl_LocalInvocationIndex] * scale; }\n");
    const GLint at = glGetUniformLocation(compute, "a"), scale = glGetUniformLocation(compute, "scale");
    EXPECT(glGetUniformLocation(compute, "unused") == -1 && at >= 4 && (scale == 1 || scale >= 4) && (scale < at || scale >= at + 1000));
    static float values[1000], wanted[1000];
    GLuint out = buffer_of(sizeof wanted, NULL);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, out);
    for (int k = 0; k < 1000; k++) { values[k] = (float)(k * 3 + 1); wanted[k] = values[k] * 2; }
    glUseProgram(compute);
    glUniform1fv(at, 1000, values);
    glUniform1f(scale, 2);
    dispatch(1, 1, 1);
    check(out, 0, 1000, (const uint32_t *)wanted, __LINE__);
    glUniform1f(at + 999, 8);
    wanted[999] = 16;
    dispatch(1, 1, 1);
    check(out, 0, 1000, (const uint32_t *)wanted, __LINE__);
    const GLenum stages[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *texts[2] = {"#version 310 es\nvoid main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }\n",
        "#version 310 es\nprecision highp float; uniform float a[1000]; uniform int k; out vec4 c; void main() { c = vec4(a[k], a[k + 1], a[k + 2], 1); }\n"};
    GLuint draw = program_of(2, stages, texts);
    for (int k = 0; k < 1000; k++) values[k] = (float)(k % 251) / 255.0f;
    glUseProgram(draw);
    glUniform1fv(glGetUniformLocation(draw, "a"), 1000, values);
    glDisable(GL_SCISSOR_TEST);
    for (int k = 0; k < 998; k += 499) {
        uint8_t pixel[4];
        glUniform1i(glGetUniformLocation(draw, "k"), k);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        EXPECT(pixel[0] == k % 251 && pixel[1] == (k + 1) % 251 && pixel[2] == (k + 2) % 251 && pixel[3] == 255);
    }
    NO_ERROR();
    glDeleteBuffers(1, &out);
    glDeleteProgram(compute);
    glDeleteProgram(draw);
}

// A capture whose rasterizer discards: its vertex stage counts each vertex once, and the captured counts are every one.
static void counted_capture(void) {
    const GLenum stages[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *texts[2] = {"#version 310 es\nlayout(binding = 0) uniform atomic_uint n; flat out uint seen;\n"
        "void main() { seen = atomicCounterIncrement(n); gl_Position = vec4(0); }\n",
        "#version 310 es\nprecision highp float; out vec4 c; void main() { c = vec4(1); }\n"};
    GLuint program = program_of(2, stages, texts);
    const char *name = "seen";
    glTransformFeedbackVaryings(program, 1, &name, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    const uint32_t first = 5, last = 5 + 40;
    GLuint counter = buffer_of(4, &first), captured = buffer_of(160, NULL);
    glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 0, counter);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, captured);
    glUseProgram(program);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 40);
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    NO_ERROR();
    check(counter, 0, 1, &last, __LINE__);
    glBindBuffer(GL_COPY_READ_BUFFER, captured);
    const uint32_t *seen = glMapBufferRange(GL_COPY_READ_BUFFER, 0, 160, GL_MAP_READ_BIT);
    uint64_t once = 0;
    for (int k = 0; k < 40; k++) { EXPECT(seen[k] >= 5 && seen[k] < 45); once |= 1ull << (seen[k] - 5); }
    EXPECT(once == (1ull << 40) - 1);
    glUnmapBuffer(GL_COPY_READ_BUFFER);
    glDeleteBuffers(1, &counter);
    glDeleteBuffers(1, &captured);
    glDeleteProgram(program);
    NO_ERROR();
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    EGLint wanted_config[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted_config, &config, 1, &found) && found == 1);
    EGLint context_attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
    EXPECT(context != EGL_NO_CONTEXT);
    EGLint surface_attributes[] = {EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surface_attributes);
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    dispatch = (PFNGLDISPATCHCOMPUTEPROC)eglGetProcAddress("glDispatchCompute");
    dispatch_indirect = (PFNGLDISPATCHCOMPUTEINDIRECTPROC)eglGetProcAddress("glDispatchComputeIndirect");
    barrier = (PFNGLMEMORYBARRIERPROC)eglGetProcAddress("glMemoryBarrier");
    EXPECT(dispatch && dispatch_indirect && barrier);
    GLint value = -1, sides[3] = {0, 0, 0};
    glGetIntegerv(GL_MINOR_VERSION, &value);
    EXPECT(value == 1 && strstr((const char *)glGetString(GL_VERSION), "OpenGL ES 3.1") != NULL);
    glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &value);
    EXPECT(value >= 128);
    glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, 2, &value);
    EXPECT(value >= 65535);
    NO_ERROR();

    // A runtime-sized array through a range at an offset; a second dispatch reads the first's words.
    uint32_t marks[256];
    for (int i = 0; i < 256; i++) marks[i] = 0xaaaa0000u + i;
    GLuint words = buffer_of(sizeof marks, marks);
    GLuint filling = compute_of(fill), doubling = compute_of(twice);
    glGetProgramiv(filling, GL_COMPUTE_WORK_GROUP_SIZE, sides);
    EXPECT(sides[0] == 8 && sides[1] == 1 && sides[2] == 1);
    EXPECT(glGetUniformLocation(filling, "scale") == 5);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 2, words, 256, 21 * 4);
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_START, 2, &value);
    EXPECT(value == 256);
    glUseProgram(filling);
    glUniform1ui(0, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    glUniform1ui(5, 7);
    dispatch(3, 1, 1);
    barrier(GL_SHADER_STORAGE_BARRIER_BIT);
    glUseProgram(doubling);
    dispatch(2, 1, 1);
    NO_ERROR();
    uint32_t wanted[256];
    memcpy(wanted, marks, sizeof wanted);
    wanted[64] = 20;
    for (unsigned i = 0; i < 20; i++) wanted[65 + i] = (i * 7 + i / 8) * (i < 8 ? 2 : 1);
    CHECK(words, 0, 256, wanted);
    // A host write between two dispatches of one program, whose uniform changes too.
    glUseProgram(filling);
    glUniform1ui(5, 1);
    dispatch(1, 1, 1);
    uint32_t nine = 9;
    glBindBuffer(GL_COPY_WRITE_BUFFER, words);
    glBufferSubData(GL_COPY_WRITE_BUFFER, 65 * 4 + 4, 4, &nine);
    glUseProgram(doubling);
    dispatch(1, 1, 1);
    uint32_t four[4] = {0, 18, 4, 6};
    CHECK(words, 65 * 4, 4, four);

    // Shared memory, a counter and an atomic.
    uint32_t zeros[8] = {0};
    GLuint sums = buffer_of(20, zeros), counters = buffer_of(12, zeros);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, sums);
    glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 1, counters);
    GLuint gathering = compute_of(gather);
    glGetProgramiv(gathering, GL_ACTIVE_ATOMIC_COUNTER_BUFFERS, &value);
    EXPECT(value == 1 && glGetUniformLocation(gathering, "counter") == -1);
    glUseProgram(gathering);
    dispatch(4, 1, 1);
    uint32_t summed[5] = {128, 496, 528, 560, 592}, counted[3] = {0, 128, 0};
    CHECK(sums, 0, 5, summed);
    CHECK(counters, 0, 3, counted);

    // Uniforms in a buffer, a uniform block and a texture, at the units and points their layouts name.
    GLuint reading = compute_of(reads), given = buffer_of(16, (uint32_t[]){1000, 2000, 3000, 4000}), out = buffer_of(20 * 16, NULL), texture = 0;
    uint32_t table[80], read[80];
    for (int i = 0; i < 80; i++) table[i] = i * i;
    const uint8_t texels[4] = {10, 20, 30, 40};
    glActiveTexture(GL_TEXTURE2);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, 2, 2, 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindBufferBase(GL_UNIFORM_BUFFER, 3, given);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, out);
    glUseProgram(reading);
    glUniform4uiv(3, 20, table);
    dispatch(20, 1, 1);
    for (int i = 0; i < 80; i++) read[i] = table[i] + 1000 * (i % 4 + 1) + (i % 4 == 0 ? texels[i / 4 & 3] : i % 4 == 3 ? 1 : 0);
    CHECK(out, 0, 80, read);

    // An indirect dispatch whose counts the dispatch before it wrote.
    GLuint arguments = buffer_of(16, zeros);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, arguments);
    glUseProgram(compute_of(counts));
    dispatch(1, 1, 1);
    glUseProgram(gathering);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, sums);
    glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, arguments);
    dispatch_indirect(4);
    barrier(GL_ALL_BARRIER_BITS);
    NO_ERROR();
    summed[0] = 128 + 96;
    CHECK(sums, 0, 5, summed);

    // A draw of the vertices a dispatch writes, in a pass after it, then one before and one after a dispatch.
    GLuint at = buffer_of(32, zeros), array = 0;
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, at);
    GLuint placing = compute_of(vertices);
    const GLenum stages[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *drawing_texts[2] = {
        "#version 310 es\nlayout(location = 0) in vec2 at;\nvoid main() { gl_Position = vec4(at, 0.0, 1.0); }\n",
        "#version 310 es\nprecision highp float;\nlayout(location = 2) uniform vec4 tint;\nout vec4 color;\nvoid main() { color = tint; }\n"};
    GLuint drawing = program_of(2, stages, drawing_texts);
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glBindBuffer(GL_ARRAY_BUFFER, at);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(drawing);
    glUniform4f(2, 1, 0, 0, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);      // every vertex at the origin: nothing
    glUseProgram(placing);
    dispatch(1, 1, 1);
    barrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
    glUseProgram(drawing);
    glUniform4f(2, 0, 1, 0, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    uint32_t pixels[16];
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    for (int i = 0; i < 16; i++) EXPECT(pixels[i] == 0xff00ff00u);

    // Storage in a draw's stages: two draws of a pass a barrier parts, then a dispatch on what they wrote.
    const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    const uint32_t seen[5] = {0, 0, 0, 0, 40};
    GLuint corner_buffer = buffer_of(sizeof corners, corners), seen_buffer = buffer_of(sizeof seen, seen);
    GLuint marks_buffer = buffer_of(64, NULL), fragments = buffer_of(4, zeros);
    uint32_t marked[16], colors[16], all = 32, noted[5] = {40, 41, 42, 43, 40};
    for (int i = 0; i < 16; i++) marked[i] = 1;
    glBufferData(GL_SHADER_STORAGE_BUFFER, 4, zeros, GL_DYNAMIC_COPY);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, marks_buffer);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 64, marked);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, corner_buffer);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, seen_buffer);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, marks_buffer);
    glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 2, fragments);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, at);
    const char *storing_texts[2] = {storing_vertex, storing_fragment};
    GLuint storing = program_of(2, stages, storing_texts);
    glBindVertexArray(0);
    glUseProgram(storing);
    glUniform1ui(0, 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    barrier(GL_SHADER_STORAGE_BARRIER_BIT);
    glUniform1ui(0, 5);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (int i = 0; i < 16; i++) {
        marked[i] = (1 * 3 + 2 + i) * 3 + 5 + i;
        colors[i] = 0xff000000u | marked[i];
        if (pixels[i] != colors[i]) { fprintf(stderr, "pixel %d: %08x, expected %08x\n", i, pixels[i], colors[i]); exit(1); }
        marked[i] += 100;
    }
    glUseProgram(compute_of(more));
    dispatch(1, 1, 1);
    CHECK(marks_buffer, 0, 16, marked);
    CHECK(seen_buffer, 0, 5, noted);
    CHECK(fragments, 0, 1, &all);
    glBindVertexArray(array);
    glUseProgram(drawing);

    dispatch(1, 1, 1);                          // not a compute program
    ERROR_IS(GL_INVALID_OPERATION);
    glUseProgram(placing);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ERROR_IS(GL_INVALID_OPERATION);
    dispatch(65536, 1, 1);
    ERROR_IS(GL_INVALID_VALUE);
    dispatch(0, 1, 1);
    NO_ERROR();
    dispatch_indirect(2);
    ERROR_IS(GL_INVALID_VALUE);
    dispatch_indirect(8);                       // past the buffer's end
    ERROR_IS(GL_INVALID_OPERATION);
    barrier(0x80000000u);
    ERROR_IS(GL_INVALID_VALUE);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, at, 4, 8);
    ERROR_IS(GL_INVALID_VALUE);
    glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 8, at);
    ERROR_IS(GL_INVALID_VALUE);
    glBindBuffer(GL_COPY_READ_BUFFER, at);
    EXPECT(glMapBufferRange(GL_COPY_READ_BUFFER, 0, 4, GL_MAP_READ_BIT) != NULL);
    dispatch(1, 1, 1);                          // a mapped buffer
    ERROR_IS(GL_INVALID_OPERATION);
    glUnmapBuffer(GL_COPY_READ_BUFFER);
    // A deleted buffer leaves its binding points.
    glDeleteBuffers(1, &at);
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, 0, &value);
    EXPECT(value == 0);
    dispatch(1, 1, 1);                          // unbound: scratch memory
    glFinish();
    NO_ERROR();
    shared_components();
    padded_operands();
    large_blocks();
    // (MoltenVK has no transform feedback: Metal alone captures.)
    const char *target = getenv("TEZHIP_GL_TARGET");
    if (target && strcmp(target, "metal") == 0) counted_capture();
    // An ES 3.0 context takes none of it.
    context_attributes[3] = 0;
    EGLContext older = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
    EXPECT(older != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, older));
    EXPECT(glCreateShader(GL_COMPUTE_SHADER) == 0);
    ERROR_IS(GL_INVALID_ENUM);
    dispatch(1, 1, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, older);
    eglDestroyContext(display, context);
    eglDestroySurface(display, surface);
    EXPECT(eglTerminate(display));
    puts("compute: storage, shared memory, counters, uniforms, textures, indirect dispatches and draws match");
    return 0;
}
