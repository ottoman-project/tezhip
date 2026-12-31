// Tezhip's blocks of inputs and outputs (GL_EXT_shader_io_blocks) and implicit conversions
// (GL_EXT_shader_implicit_conversions), in ES 3.1 contexts by their extensions and in ES 3.2 ones: named,
// nameless, located and arrayed blocks drawn and captured, each value checked in the fragment stage or here; the operators,
// calls and returns that convert; and what neither language takes.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected %s\n", __FILE__, __LINE__, e, #wanted); exit(1); } } while (0)


// A program of the stages, capturing `varyings`; 0 when it does not compile or link and `may_fail`.
static GLuint program_with(int count, const GLenum *stages, const char **texts, int captures, const char **varyings, int may_fail) {
    GLuint program = glCreateProgram();
    if (captures) glTransformFeedbackVaryings(program, captures, varyings, GL_INTERLEAVED_ATTRIBS);
    for (int k = 0; k < count; k++) {
        GLuint shader = glCreateShader(stages[k]);
        NO_ERROR();
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        GLint type = 0;
        glGetShaderiv(shader, GL_SHADER_TYPE, &type);
        EXPECT(type == (GLint)stages[k]);
        GLint compiled = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (!compiled && !may_fail) {
            char log[4096];
            glGetShaderInfoLog(shader, sizeof log, NULL, log);
            fprintf(stderr, "compile failed:\n%s\n", log);
            exit(1);
        }
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked && may_fail) { glDeleteProgram(program); NO_ERROR(); return 0; }
    if (!linked) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    NO_ERROR();
    return program;
}

static int minor;
static GLuint results;
static PFNGLDISPATCHCOMPUTEPROC dispatch;
static PFNGLMEMORYBARRIERPROC barrier;
static PFNGLGETPROGRAMRESOURCELOCATIONPROC resource_location;

// `text` under the version's own first lines.
static const char *shader_text(const char *text, const char *extension) {
    static char made[8][8192];
    static int next;
    char *out = made[next = (next + 1) % 8];
    if (minor == 2 && !strstr(extension, "implicit")) snprintf(out, sizeof made[0], "#version 320 es\nprecision highp float;\nprecision highp int;\n%s", text);
    else snprintf(out, sizeof made[0], "#version 3%d0 es\n#extension %s : require\nprecision highp float;\nprecision highp int;\n%s", minor, extension, text);
    return out;
}

static GLuint drawn_with(const char *vertex, const char *fragment, int captures, const char **varyings, int may_fail) {
    const GLenum stages[] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *texts[] = {shader_text(vertex, "GL_EXT_shader_io_blocks"), shader_text(fragment, "GL_OES_shader_io_blocks")};
    return program_with(2, stages, texts, captures, varyings, may_fail);
}

#define BLOCKS(DIRECTION) \
    "layout(location = 0) " DIRECTION " vec2 plain;\n" \
    DIRECTION " Named { vec4 a; flat ivec2 b; float c[2]; } "
#define MORE(DIRECTION) \
    DIRECTION " Loose { flat uint loose; };\n" \
    "layout(location = 2) " DIRECTION " Placed { mat2 x; layout(location = 6) vec3 z; } placed;\n" \
    DIRECTION " Several { float q[2]; flat int r; } "

static const char *vertex_text =
    "out gl_PerVertex { vec4 gl_Position; float gl_PointSize; };\n" BLOCKS("out") "named;\n" MORE("out") "several[2];\n"
    "void main() {\n    vec2 at = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0;\n    gl_Position = vec4(at, 0.0, 1.0);\n    gl_PointSize = 1.0;\n"
    "    plain = vec2(5.0, 6.0);\n    named.a = vec4(at, 1.0, 2.0);\n    named.b = ivec2(-3, 4);\n    named.c = float[2](0.5, 1.5);\n    loose = 7u;\n"
    "    placed.x = mat2(1.0, 2.0, 3.0, 4.0);\n    placed.z = vec3(17.0, 18.0, 19.0);\n"
    "    for (int k = 0; k < 2; k++) {\n        several[k].q[0] = float(k) + 0.5;\n"
    "        several[k].q[1] = -float(k);\n        several[k].r = 100 + k;\n    }\n}\n";
// The same blocks under other instance names, each value checked: a bit each.
static const char *fragment_text =
    BLOCKS("in") "seen;\n" MORE("in") "each[2];\nuniform int one;\nlayout(location = 0) out uvec4 color;\n"
    "bool near(float a, float b) { return abs(a - b) < 0.001; }\n"
    "void main() {\n    uint bits = 0u;\n    vec2 at = gl_FragCoord.xy / 8.0 - 1.0;\n"
    "    if (near(plain.x, 5.0) && near(plain.y, 6.0)) bits |= 1u;\n"
    "    if (all(lessThan(abs(seen.a - vec4(at, 1.0, 2.0)), vec4(0.001)))) bits |= 2u;\n    if (seen.b == ivec2(-3, 4)) bits |= 4u;\n"
    "    if (near(seen.c[one - 1], 0.5) && near(seen.c[one], 1.5)) bits |= 8u;\n"
    "    if (near(placed.x[0].y, 2.0) && near(placed.x[one].x, 3.0)) bits |= 16u;\n    if (loose == 7u) bits |= 32u;\n"
    "    if (near(placed.z.x, 17.0) && near(placed.z.z, 19.0)) bits |= 64u;\n"
    "    bool good = true;\n    for (int k = 0; k < 2; k++) {\n        int j = k * one;\n"
    "        good = good && near(each[j].q[0], float(k) + 0.5);\n"
    "        good = good && near(each[j].q[one], -float(k)) && each[j].r == 100 + k;\n    }\n    if (good) bits |= 128u;\n"
    "    if (each[1].r == 101 && near(each[0].q[0], 0.5)) bits |= 256u;\n    color = uvec4(bits, 0u, 0u, 1u);\n}\n";

static void blocks(void) {
    GLuint program = drawn_with(vertex_text, fragment_text, 0, NULL, 0), texture, fb;
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "one"), 1);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32UI, 16, 16);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glViewport(0, 0, 16, 16);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    static uint32_t pixels[256][4];
    glReadPixels(0, 0, 16, 16, GL_RGBA_INTEGER, GL_UNSIGNED_INT, pixels);
    NO_ERROR();
    for (int k = 0; k < 256; k++) {
        if (pixels[k][0] != 511) { fprintf(stderr, "ES 3.%d: pixel %d has 0x%x\n", minor, k, pixels[k][0]); exit(1); }
    }
    glDeleteProgram(program);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(1, &texture);
    // A separable program's outputs by name.
    const GLenum stage = GL_VERTEX_SHADER;
    const char *text = shader_text(vertex_text, "GL_EXT_shader_io_blocks");
    PFNGLCREATESHADERPROGRAMVPROC create = (PFNGLCREATESHADERPROGRAMVPROC)eglGetProcAddress("glCreateShaderProgramv");
    GLuint alone = create(stage, 1, &text);
    GLint linked = 0;
    glGetProgramiv(alone, GL_LINK_STATUS, &linked);
    EXPECT(linked && resource_location(alone, GL_PROGRAM_OUTPUT, "Placed.x") == 2);
    EXPECT(resource_location(alone, GL_PROGRAM_OUTPUT, "Placed.z") == 6 && resource_location(alone, GL_PROGRAM_OUTPUT, "plain") == 0);
    glDeleteProgram(alone);
    NO_ERROR();
}

// The blocks' members captured (host Vulkan has no transform feedback here).
static void captures(void) {
    const char *names[] = {"Named.b", "Named.c[1]", "loose", "Placed.x", "Several[1].q", "Placed.z", "Several[1].r", "plain"};
    GLuint program = drawn_with(vertex_text, fragment_text, 8, names, 0), buffer;
    glUseProgram(program);
    glGenBuffers(1, &buffer);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 4096, NULL, GL_DYNAMIC_READ);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 3);
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    const uint32_t *r = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 4096, GL_MAP_READ_BIT);
    NO_ERROR();
    const float wanted[] = {0, 0, 1.5f, 0, 1, 2, 3, 4, 1.5f, -1, 17, 18, 19, 0, 5, 6};
    for (int k = 0; k < 48; k++) {
        const int at = k % 16;
        if (at == 0 || at == 1) EXPECT((int32_t)r[k] == (at ? 4 : -3));
        else if (at == 3) EXPECT(r[k] == 7);
        else if (at == 13) EXPECT(r[k] == 101);
        else EXPECT(!memcmp(&r[k], &wanted[at], 4));
    }
    glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    glDeleteBuffers(1, &buffer);
    glDeleteProgram(program);
    const char *unknown[][1] = {{"Named"}, {"Named.none"}, {"Several.q"}, {"Several[2].q"}, {"named.a"}};
    for (int k = 0; k < 5; k++) EXPECT(!drawn_with(vertex_text, fragment_text, 1, unknown[k], 1));
    const char *twice[] = {"Named.c", "Named.c[1]"};
    EXPECT(!drawn_with(vertex_text, fragment_text, 2, twice, 1));
}

// What the language refuses, each beside one it takes.
static void refusals(void) {
#define VERTEX(DECLARATIONS, BODY) DECLARATIONS "void main() { gl_Position = vec4(0.0); " BODY " }\n"
#define FRAGMENT(DECLARATIONS, BODY) "layout(location = 0) out vec4 color;\n" DECLARATIONS "void main() { color = vec4(0.0); " BODY " }\n"
    static const struct { int good; const char *vertex, *fragment; } pairs[] = {
        {1, VERTEX("out B { float x; } b;\n", "b.x = 1.0;"), FRAGMENT("in B { float x; };\n", "color.x = x;")},
        {0, VERTEX("out B { float x; } b;\n", "b.x = 1.0;"), FRAGMENT("in B { vec2 x; };\n", "color.xy = x;")},
        {0, VERTEX("out B { float x; } b[1];\n", "b[0].x = 1.0;"), FRAGMENT("in B { float x; } b[2];\n", "color.x = b[0].x + b[1].x;")},
        {0, VERTEX("out B { float x; } b[2];\n", "b[0].x = 1.0;"), FRAGMENT("in B { float x; } b;\n", "color.x = b.x;")},
        {0, VERTEX("", ""), FRAGMENT("in B { float x; };\n", "color.x = x;")},
        {0, VERTEX("layout(location = 1) out B { float x; } b;\n", "b.x = 1.0;"), FRAGMENT("layout(location = 2) in B { float x; };\n", "color.x = x;")},
        {1, VERTEX("layout(location = 1) out B { float x; } b;\nlayout(location = 2) out float y;\n", "b.x = y = 1.0;"), FRAGMENT("", "")},
        {0, VERTEX("layout(location = 1) out B { mat2 x; } b;\nlayout(location = 2) out float y;\n", "y = 1.0;"), FRAGMENT("", "")},
        {0, VERTEX("layout(location = 1) out B { float x; } b[3];\nlayout(location = 3) out float y;\n", "y = 1.0;"), FRAGMENT("", "")},
        {0, VERTEX("out B { layout(location = 1) float x; float y; } b;\n", "b.x = 1.0;"), FRAGMENT("", "")},
        {0, VERTEX("in B { float x; } b;\n", ""), FRAGMENT("", "")},
        {0, VERTEX("", ""), FRAGMENT("out B { vec4 x; } b;\n", "")},
        {0, VERTEX("out B { flat int x; } b;\n", "b.x = 1;"), FRAGMENT("in B { int x; } b;\n", "color.x = float(b.x);")},
        {0, VERTEX("out gl_PerVertex { vec4 gl_Position; float mine; };\n", ""), FRAGMENT("", "")},
    };
    for (size_t k = 0; k < sizeof pairs / sizeof pairs[0]; k++) {
        GLuint program = drawn_with(pairs[k].vertex, pairs[k].fragment, 0, NULL, 1);
        if (!program != !pairs[k].good) { fprintf(stderr, "ES 3.%d: pair %zu\n", minor, k); exit(1); }
        glDeleteProgram(program);
    }
    // Without the extension, 3.10 has no such block.
    const GLenum stages[] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *texts[] = {"#version 310 es\nout B { float x; } b;\nvoid main() { b.x = 1.0; gl_Position = vec4(0.0); }\n", "#version 310 es\nvoid main() {}\n"};
    EXPECT(!program_with(2, stages, texts, 0, NULL, 1));
}

static GLuint compute_of(const char *text, const char *extension, int may_fail) {
    const GLenum stage = GL_COMPUTE_SHADER;
    const char *full = shader_text(text, extension);
    return program_with(1, &stage, &full, 0, NULL, may_fail);
}

#define COMPUTE "layout(local_size_x = 1) in;\nlayout(std430, binding = 0) buffer R { int i; uint u; float f; uint r[]; };\n"

static void conversions(void) {
    GLuint program = compute_of(COMPUTE
        "uint which(uint a, float b) { return 1u; }\nuint which(float a, float b) { return 2u; }\nuint which(int a, int b) { return 3u; }\n"
        "float half_of(float a) { return a * 0.5; }\nuint returned(int a) { return a; }\nvoid give(out int a) { a = -5; }\n"
        "const float constant = 3;\nconst uvec2 pair = ivec2(4, 5);\nstruct S { float a; uint b; };\n"
        "void main() {\n    ivec3 v = ivec3(i, i + 1, i + 2);\n    float x = i;\n    uint n = i;\n    vec3 w = v;\n    uvec3 k = v;\n"
        "    r[0] = uint(x) + uint(w.z);\n    r[1] = n + k.y;\n    r[2] = i + u;\n    r[3] = uint(i * f * 10.0);\n    r[4] = u * i;\n"
        "    r[5] = uint((v + vec3(0.5)).y * 2.0);\n    r[6] = uint(i < f) + 2u * uint(u > i) + 4u * uint(v == k) + 8u * uint(i == u);\n"
        "    r[7] = i > 0 ? u : i;\n    x += i;\n    x *= u;\n    r[8] = uint(x);\n    n %= 3;\n    n |= 8;\n    n <<= 1;\n    r[9] = n;\n"
        "    r[10] = which(i, i);\n    r[11] = which(u, i);\n    r[12] = which(f, i);\n    r[13] = uint(half_of(i) * 4.0);\n    r[14] = returned(i);\n"
        "    float got;\n    give(got);\n    r[15] = uint(-got);\n    r[16] = uint(max(i, 3.5) * 2.0);\n    r[17] = min(i, u);\n"
        "    r[18] = uint(constant) + pair.y;\n    S s = S(i, i);\n    r[19] = uint(s.a) * 10u + s.b;\n    r[20] = (i & 3u) ^ u;\n"
        "    r[21] = uint(mix(i, u, 0.5) * 2.0);\n    float list[2] = float[2](i, u);\n    r[22] = uint(list[0] + list[1]);\n    r[23] = u >> i;\n"
        "    mat2 m = mat2(i);\n    r[24] = uint((m * i)[1].y);\n}\n", "GL_EXT_shader_implicit_conversions", 0);
    static const union { int32_t i; uint32_t u; float f; } from[3] = {{.i = 2}, {.u = 9}, {.f = 2.5f}};
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 12, from);
    glUseProgram(program);
    dispatch(1, 1, 1);
    barrier(GL_ALL_BARRIER_BITS);
    const uint32_t *r = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 12, 25 * 4, GL_MAP_READ_BIT);
    NO_ERROR();
    static const uint32_t wanted[25] = {6, 5, 11, 50, 18, 7, 7, 9, 36, 20, 3, 1, 2, 4, 2, 5, 7, 2, 8, 22, 11, 11, 11, 2, 4};
    for (int k = 0; k < 25; k++) if (r[k] != wanted[k]) { fprintf(stderr, "ES 3.%d: result %d is %u, not %u\n", minor, k, r[k], wanted[k]); exit(1); }
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    glDeleteProgram(program);
    // Neither uint nor float is the better for an int; nothing converts to int or bool; an index stays an integer.
    static const char *refused[] = {"uint f(uint a) { return 1u; }\nuint f(float a) { return 2u; }\nvoid main() { r[0] = f(i); }\n",
        "uint f2(uint a, float b) { return 1u; }\nuint f2(float a, float b) { return 2u; }\nvoid main() { r[0] = f2(i, f); }\n",
        "void main() { i = u; }\n", "void main() { i = f; }\n", "void main() { bool b = i; }\n", "void main() { u = f; }\n",
        "void main() { vec2 v = i; }\n", "void main() { r[f] = 1u; }\n", "void main() { f = i << 1.0; }\n"};
    for (size_t k = 0; k < sizeof refused / sizeof refused[0]; k++) {
        char text[1024];
        snprintf(text, sizeof text, COMPUTE "%s", refused[k]);
        if (compute_of(text, "GL_EXT_shader_implicit_conversions", 1)) { fprintf(stderr, "ES 3.%d: conversion %zu compiled\n", minor, k); exit(1); }
    }
    // Without the extension nothing converts.
    EXPECT(!compute_of(COMPUTE "void main() { f = i; }\n", "GL_EXT_gpu_shader5", 1) && !compute_of(COMPUTE "void main() { u = i; }\n", "GL_EXT_gpu_shader5", 1));
    EXPECT(compute_of(COMPUTE "void main() { f = float(i); }\n", "GL_EXT_gpu_shader5", 1));
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    EGLint wanted_config[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted_config, &config, 1, &found) && found == 1);
    EGLint surface_attributes[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surface_attributes);
    dispatch = (PFNGLDISPATCHCOMPUTEPROC)eglGetProcAddress("glDispatchCompute");
    barrier = (PFNGLMEMORYBARRIERPROC)eglGetProcAddress("glMemoryBarrier");
    resource_location = (PFNGLGETPROGRAMRESOURCELOCATIONPROC)eglGetProcAddress("glGetProgramResourceLocation");
    EXPECT(dispatch && barrier && resource_location);
    for (minor = 1; minor <= 2; minor++) {
        EGLint context_attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, minor, EGL_NONE};
        EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
        EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
        GLint got[2];
        glGetIntegerv(GL_MAJOR_VERSION, &got[0]);
        glGetIntegerv(GL_MINOR_VERSION, &got[1]);
        EXPECT(got[0] == 3 && got[1] == minor);
        EXPECT(strstr((const char *)glGetString(GL_VERSION), minor == 2 ? "OpenGL ES 3.2" : "OpenGL ES 3.1"));
        const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
        EXPECT(strstr(extensions, "GL_EXT_shader_io_blocks") && strstr(extensions, "GL_OES_shader_io_blocks") &&
            strstr(extensions, "GL_EXT_shader_implicit_conversions"));
        glGenBuffers(1, &results);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
        glBufferData(GL_SHADER_STORAGE_BUFFER, 4096, NULL, GL_DYNAMIC_COPY);
        blocks();
        const char *target = getenv("TEZHIP_GL_TARGET");
        if (!target || strcmp(target, "vulkan")) captures();
        refusals();
        conversions();
        NO_ERROR();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
    }
    eglTerminate(display);
    puts("blocks of inputs and outputs, their captures, and implicit conversions match");
    return 0;
}
