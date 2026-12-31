// Tezhip's images in an ES 3.1 context, each texel read back and checked against values computed here:
// stores and loads of 2D, 2D array, cube and 3D images, whole and one layer or slice, of levels past the first, in the
// texture's format and another of its size; arrays of images; what a dispatch or a draw's stages wrote read by the next,
// through an image, a sampler and glReadPixels; texels outside an image, and units without one; queries and errors.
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
static PFNGLMEMORYBARRIERPROC barrier;
static PFNGLBINDIMAGETEXTUREPROC bind_image;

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


static GLuint texture_of(GLenum target, int levels, GLenum format, int width, int height, int depth) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(target, texture);
    if (depth) glTexStorage3D(target, levels, format, width, height, depth);
    else glTexStorage2D(target, levels, format, width, height);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, levels > 1 ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    NO_ERROR();
    return texture;
}

// Writes base + x + 16 y + 256 z to every texel; TYPE an image type of three coordinates.
#define STORE3(TYPE) "#version 310 es\n" \
    "layout(local_size_x = 1) in;\n" \
    "layout(r32ui, binding = 1) writeonly uniform highp " TYPE " to;\n" \
    "layout(location = 0) uniform uint base;\n" \
    "void main() { ivec3 p = ivec3(gl_GlobalInvocationID); imageStore(to, p, uvec4(base + uint(p.x + 16 * p.y + 256 * p.z))); }\n"
#define LOAD3(TYPE) "#version 310 es\n" \
    "layout(local_size_x = 1) in;\n" \
    "layout(r32ui, binding = 1) readonly uniform highp " TYPE " from;\n" \
    "layout(std430, binding = 0) buffer Out { uint texels[]; };\n" \
    "void main() { ivec3 p = ivec3(gl_GlobalInvocationID), n = ivec3(gl_NumWorkGroups);\n" \
    "    texels[p.x + n.x * (p.y + n.y * p.z)] = imageLoad(from, p).x; }\n"
// One layer or slice through a 2D image, updated in place.
static const char *update =
    "#version 310 es\n"
    "layout(local_size_x = 1) in;\n"
    "layout(r32ui, binding = 1) uniform highp uimage2D both;\n"
    "void main() { ivec2 p = ivec2(gl_GlobalInvocationID); imageStore(both, p, imageLoad(both, p) * 2u + 1u); }\n";
static const char *sizes =
    "#version 310 es\n"
    "layout(local_size_x = 1) in;\n"
    "layout(r32ui, binding = 1) readonly uniform highp uimage2D a;\n"
    "layout(r32ui, binding = 2) readonly uniform highp uimage2DArray b;\n"
    "layout(r32ui, binding = 3) readonly uniform highp uimage3D c;\n"
    "layout(r32ui, binding = 4) readonly uniform highp uimageCube d;\n"
    "layout(std430, binding = 0) buffer Out { ivec4 a_size, b_size, c_size, d_size; uvec4 outside; };\n"
    "void main() {\n"
    "    a_size = ivec4(imageSize(a), 0, 0); b_size = ivec4(imageSize(b), 0); c_size = ivec4(imageSize(c), 0); d_size = ivec4(imageSize(d), 0, 0);\n"
    "    outside = uvec4(imageLoad(a, ivec2(-1, 0)).x, imageLoad(a, ivec2(0, 1000)).x, imageLoad(b, ivec3(0, 0, 77)).x, imageLoad(c, ivec3(0, 0, 77)).x);\n"
    "}\n";
// Floats: an array of images, of consecutive units.
static const char *floats =
    "#version 310 es\n"
    "layout(local_size_x = 4, local_size_y = 4) in;\n"
    "layout(rgba8, binding = 5) writeonly uniform highp image2D to[2];\n"
    "void main() { ivec2 p = ivec2(gl_GlobalInvocationID); vec4 v = vec4(p, 7, 255) / 255.0;\n"
    "    imageStore(to[0], p, v); imageStore(to[1], p, v.yxzw); imageStore(to[0], p + ivec2(4, 0), vec4(1)); }\n";
static const char *covering =
    "#version 310 es\n"
    "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0.0, 1.0); }\n";
static const char *marking =
    "#version 310 es\n"
    "precision highp float;\n"
    "layout(r32ui, binding = 1) uniform highp uimage2D both;\n"
    "layout(location = 0) uniform uint add;\n"
    "out vec4 color;\n"
    "void main() { ivec2 p = ivec2(gl_FragCoord.xy); uint v = imageLoad(both, p).x * 3u + add; imageStore(both, p, uvec4(v)); color = vec4(float(v) / 255.0, 0, 0, 1); }\n";
static const char *sampling =
    "#version 310 es\n"
    "precision highp float;\n"
    "layout(binding = 3) uniform highp usampler2D from;\n"
    "out vec4 color;\n"
    "void main() { color = vec4(float(texelFetch(from, ivec2(gl_FragCoord.xy), 0).x) / 255.0, 0, 0, 1); }\n";

static uint32_t wanted[4096];
static GLuint out;
static void expect_loaded(GLuint loading, int width, int height, int depth, int line) {
    glUseProgram(loading);
    dispatch(width, height, depth);
    check(out, 0, width * height * depth, wanted, line);
}

// Image atomics (GL_OES_shader_image_atomic): 256 invocations on one texel of each kind of image, in the layer (face,
// slice) `z`: what they saw is each count once; each operation's result on its own texel, of ints and uints; and floats
// exchanged, whose program works on their bits, then loaded and sampled as floats by others.
static void atomics(void) {
    static const struct { GLenum target; const char *image, *at; int depth; } kinds[4] = {{GL_TEXTURE_2D, "image2D", "ivec2(x, 1)", 0},
        {GL_TEXTURE_2D_ARRAY, "image2DArray", "ivec3(x, 1, 2)", 3}, {GL_TEXTURE_3D, "image3D", "ivec3(x, 1, 2)", 4}, {GL_TEXTURE_CUBE_MAP, "imageCube", "ivec3(x, 1, 2)", 0}};
    static const struct { GLenum format; const char *layout, *type, *prefix; } types[3] = {{GL_R32UI, "r32ui", "uint", "u"}, {GL_R32I, "r32i", "int", "i"}, {GL_R32F, "r32f", "float", ""}};
    const char *target = getenv("TEZHIP_GL_TARGET");
    const int host = target && !strcmp(target, "vulkan");
    GLuint seen = buffer_of(1024 * 4, NULL);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, seen);
    for (int k = 0; k < 4; k++) for (int t = 0; t < 3; t++) {
        // Level 1 of two, 8 by 8. MoltenVK 1.4.1 gives atomic usage to integer images of one level alone, without which Metal
        // works on the first level and slice whichever is named: one level there, and floats in 2D images only.
        if (host && t == 2 && k != 0) continue;
        const int side = host ? 8 : 16;
        GLuint texture = texture_of(kinds[k].target, host ? 1 : 2, types[t].format, side, side, k == 2 && !host ? 8 : kinds[k].depth);
        bind_image(0, texture, host ? 0 : 1, GL_TRUE, 0, GL_READ_WRITE, types[t].format);
        char text[4096];
        const char *head = "#version 310 es\n#extension GL_OES_shader_image_atomic : require\nlayout(local_size_x = 64) in; precision highp float; precision highp int;\n"
            "layout(%s, binding = 0) uniform highp %s%s image; layout(std430, binding = 0) buffer Seen { %s seen[]; };\n#define AT(x) %s\n%s";
        const char *body = t == 2 ?
            // Every invocation's value goes in once and comes out once, the last left in the texel, and read in the same program after.
            "void main() { int i = int(gl_GlobalInvocationID.x); int x = 0; seen[i] = imageAtomicExchange(image, AT(x), float(i) + 1.5);\n"
            "x = 1; if (i == 0) { imageStore(image, AT(x), vec4(-2.25)); memoryBarrierImage(); seen[300] = imageLoad(image, AT(x)).x; seen[301] = imageLoad(image, AT(x)).w;\n"
            "x = -1; seen[302] = imageLoad(image, AT(x)).x; } }" :
            "void main() { int i = int(gl_GlobalInvocationID.x); T v = T(i); int x = 0; seen[i] = imageAtomicAdd(image, AT(x), T(1));\n"
            "x = 1; imageAtomicMax(image, AT(x), v); x = 2; imageAtomicMin(image, AT(x), -v); x = 3; imageAtomicOr(image, AT(x), v);\n"
            "x = 4; imageAtomicXor(image, AT(x), v * T(3)); x = 5; imageAtomicAnd(image, AT(x), v | T(0x700));\n"
            "x = 6; if (i == 7) seen[300] = imageAtomicExchange(image, AT(x), T(77)); x = 7; if (i == 9) { seen[301] = imageAtomicCompSwap(image, AT(x), T(5), T(6)); seen[302] = imageAtomicCompSwap(image, AT(x), T(0), T(8)); }\n}";
        char defines[64];
        snprintf(defines, sizeof defines, "#define T %s\n", types[t].type);
        snprintf(text, sizeof text, head, types[t].layout, types[t].prefix, kinds[k].image, types[t].type, kinds[k].at, defines);
        strcat(text, body);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, seen);
        glUseProgram(compute_of(text));
        dispatch(4, 1, 1);
        barrier(GL_ALL_BARRIER_BITS);
        NO_ERROR();
        const uint32_t *mapped = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 1024 * 4, GL_MAP_READ_BIT);
        EXPECT(mapped);
        uint32_t got[1024];
        memcpy(got, mapped, sizeof got);
        glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
        // The texels, by a program of its own that loads them plainly and (but a cube's) samples them.
        const char *loader = "#version 310 es\nlayout(local_size_x = 8) in; precision highp float; precision highp int;\n"
            "layout(%s, binding = 0) readonly uniform highp %s%s image; layout(std430, binding = 0) buffer Seen { %s seen[]; };\n#define AT(x) %s\n"
            "void main() { int x = int(gl_GlobalInvocationID.x); seen[x] = imageLoad(image, AT(x)).x; }";
        snprintf(text, sizeof text, loader, types[t].layout, types[t].prefix, kinds[k].image, types[t].type, kinds[k].at);
        glUseProgram(compute_of(text));
        dispatch(1, 1, 1);
        barrier(GL_ALL_BARRIER_BITS);
        mapped = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 32, GL_MAP_READ_BIT);
        EXPECT(mapped);
        uint32_t texels[8];
        memcpy(texels, mapped, sizeof texels);
        glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
        int counts[258] = {0};
        for (int i = 0; i <= 256; i++) {
            uint32_t bits = i < 256 ? got[i] : texels[0];
            float f;
            memcpy(&f, &bits, 4);
            int n = t == 2 ? f == 0 ? 0 : (int)(f - 0.5f) : (int)bits;
            if (n < 0 || n > 256 || counts[n]++) { fprintf(stderr, "kind %d type %d: value %d is 0x%x\n", k, t, i, bits); exit(1); }
        }
        if (t == 2) {
            const float stored = -2.25f, one = 1;
            EXPECT(!memcmp(&got[300], &stored, 4) && !memcmp(&got[301], &one, 4) && got[302] == 0 && !memcmp(&texels[1], &stored, 4));
        } else {
            uint32_t folded = 0;
            for (uint32_t i = 0; i < 256; i++) folded ^= i * 3;
            const uint32_t expected[8] = {256, 255, t == 1 ? (uint32_t)-255 : 0, 255, folded, 0, 77, 8};
            for (int x = 0; x < 8; x++) if (texels[x] != expected[x]) { fprintf(stderr, "kind %d type %d: texel %d is 0x%x, expected 0x%x\n", k, t, x, texels[x], expected[x]); exit(1); }
            EXPECT(got[300] == 0 && got[301] == 0 && got[302] == 0);
        }
        glDeleteTextures(1, &texture);
        NO_ERROR();
    }
    // A texel stored to, then added to after a barrier, in one program: by the image's name, then as a function's parameter.
    const char *stored[2] = {"#version 310 es\n#extension GL_OES_shader_image_atomic : require\nlayout(local_size_x = 8) in; layout(r32ui, binding = 0) uniform highp uimage2D i;\n"
        "void main() { ivec2 at = ivec2(gl_WorkGroupID.xy); if (gl_LocalInvocationIndex == 0u) imageStore(i, at, uvec4(100)); barrier(); imageAtomicAdd(i, at, gl_LocalInvocationIndex); }",
        "#version 310 es\n#extension GL_OES_shader_image_atomic : require\nlayout(local_size_x = 8) in; layout(r32ui, binding = 0) uniform highp uimage2D i;\n"
        "void put(highp uimage2D p, ivec2 at) { imageStore(p, at, uvec4(200)); } void add(highp uimage2D p, ivec2 at) { imageAtomicAdd(p, at, gl_LocalInvocationIndex); }\n"
        "void main() { ivec2 at = ivec2(gl_WorkGroupID.xy); if (gl_LocalInvocationIndex == 0u) put(i, at); barrier(); add(i, at); }"};
    for (int k = 0; k < 2; k++) {
        GLuint texture = texture_of(GL_TEXTURE_2D, 1, GL_R32UI, 64, 64, 0), framebuffer;
        static uint32_t pixels[64 * 64 * 4];
        glUseProgram(compute_of(stored[k]));
        bind_image(0, texture, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
        dispatch(64, 64, 1);
        barrier(GL_FRAMEBUFFER_BARRIER_BIT);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        glReadPixels(0, 0, 64, 64, GL_RGBA_INTEGER, GL_UNSIGNED_INT, pixels);
        for (int i = 0; i < 64 * 64; i++) if (pixels[4 * i] != 100u * (k + 1) + 28) { fprintf(stderr, "stored %d: texel %d is %u\n", k, i, pixels[4 * i]); exit(1); }
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(1, &texture);
        NO_ERROR();
    }
    // A texel read, worked on by every invocation, then read again after a barrier: each reads the sum.
    {
        const uint32_t start = 5;
        GLuint texture = texture_of(GL_TEXTURE_2D, 1, GL_R32UI, 1, 1, 0), out = buffer_of(256, NULL);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, &start);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, out);
        glUseProgram(compute_of("#version 310 es\n#extension GL_OES_shader_image_atomic : require\nlayout(local_size_x = 64) in;\n"
            "layout(r32ui, binding = 0) coherent uniform highp uimage2D i; layout(std430, binding = 0) buffer B { uint seen[64]; };\n"
            "void main() { uint k = gl_LocalInvocationIndex, first = imageLoad(i, ivec2(0)).x; imageAtomicAdd(i, ivec2(0), k); memoryBarrier(); barrier();\n"
            "    uvec4 last = imageLoad(i, ivec2(0)); seen[k] = first < 5u ? 0u : last.x + last.y + last.z + last.w; }"));
        bind_image(0, texture, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
        dispatch(1, 1, 1);
        barrier(GL_ALL_BARRIER_BITS);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, out);
        const uint32_t *seen = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 256, GL_MAP_READ_BIT);
        EXPECT(seen != NULL);
        for (int k = 0; k < 64; k++) if (seen[k] != 5 + 2016 + 1) { fprintf(stderr, "read after atomics: %d sees %u\n", k, seen[k]); exit(1); }
        glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
        glDeleteBuffers(1, &out);
        glDeleteTextures(1, &texture);
        NO_ERROR();
    }
    // Refused without the extension, and on other formats.
    const char *wrong[2] = {"#version 310 es\nlayout(local_size_x = 1) in; layout(r32ui, binding = 0) uniform highp uimage2D i; void main() { imageAtomicAdd(i, ivec2(0), 1u); }",
        "#version 310 es\n#extension GL_OES_shader_image_atomic : require\nlayout(local_size_x = 1) in; layout(rgba8ui, binding = 0) writeonly uniform highp uimage2D i; void main() { imageAtomicAdd(i, ivec2(0), 1u); }"};
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
        glShaderSource(shader, 1, &wrong[k], NULL);
        glCompileShader(shader);
        GLint status = 1;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        EXPECT(!status);
        glDeleteShader(shader);
    }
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
    EGLint surface_attributes[] = {EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surface_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    dispatch = (PFNGLDISPATCHCOMPUTEPROC)eglGetProcAddress("glDispatchCompute");
    barrier = (PFNGLMEMORYBARRIERPROC)eglGetProcAddress("glMemoryBarrier");
    bind_image = (PFNGLBINDIMAGETEXTUREPROC)eglGetProcAddress("glBindImageTexture");
    EXPECT(dispatch && barrier && bind_image);
    GLint value = -1;
    glGetIntegerv(GL_MAX_IMAGE_UNITS, &value);
    EXPECT(value >= 4);
    glGetIntegeri_v(GL_IMAGE_BINDING_FORMAT, 3, &value);
    EXPECT(value == GL_R32UI);
    out = buffer_of(sizeof wanted, NULL);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, out);

    // Whole images of a level past the first, then one layer updated alone, for each kind of three coordinates.
    const char *stores[3] = {STORE3("uimage2DArray"), STORE3("uimage3D"), STORE3("uimageCube")};
    const char *loads[3] = {LOAD3("uimage2DArray"), LOAD3("uimage3D"), LOAD3("uimageCube")};
    const GLenum targets[3] = {GL_TEXTURE_2D_ARRAY, GL_TEXTURE_3D, GL_TEXTURE_CUBE_MAP};
    GLuint textures[3], updating = compute_of(update), marker = 0;
    const GLenum stages[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *marks[2] = {covering, marking};
    marker = program_of(2, stages, marks);
    glViewport(0, 0, 4, 4);
    for (int k = 0; k < 3; k++) {
        const int depth = k == 0 ? 5 : k == 1 ? 4 : 6;
        textures[k] = texture_of(targets[k], 2, GL_R32UI, 8, 8, k == 2 ? 0 : k == 1 ? 8 : 5);
        GLuint storing = compute_of(stores[k]), loading = compute_of(loads[k]);
        bind_image(1, textures[k], 1, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
        glUseProgram(storing);
        glUniform1ui(0, 1000 * (k + 1));
        dispatch(4, 4, depth);
        barrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        for (int i = 0; i < 16 * depth; i++) wanted[i] = 1000 * (k + 1) + i % 4 + 16 * (i / 4 % 4) + 256 * (i / 16);
        expect_loaded(loading, 4, 4, depth, __LINE__);
        // Twice: the second update reads the first's.
        bind_image(1, textures[k], 1, GL_FALSE, 2, GL_READ_WRITE, GL_R32UI);
        glUseProgram(updating);
        dispatch(4, 4, 1);
        barrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        dispatch(4, 4, 1);
        for (int i = 32; i < 48; i++) wanted[i] = (wanted[i] * 2 + 1) * 2 + 1;
        bind_image(1, textures[k], 1, GL_TRUE, 0, GL_READ_ONLY, GL_R32UI);
        expect_loaded(loading, 4, 4, depth, __LINE__);
        // From two draws of a pass, a barrier between; a slice bound to be read alone keeps its texels.
        bind_image(1, textures[k], 1, GL_FALSE, 3, GL_READ_WRITE, GL_R32UI);
        glUseProgram(marker);
        glUniform1ui(0, 9);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        barrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        glUniform1ui(0, 4);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        for (int i = 48; i < 64; i++) wanted[i] = (wanted[i] * 3 + 9) * 3 + 4;
        bind_image(1, textures[k], 1, GL_TRUE, 0, GL_READ_ONLY, GL_R32UI);
        expect_loaded(loading, 4, 4, depth, __LINE__);
        NO_ERROR();
    }

    // Sizes, and texels outside.
    GLuint plain = texture_of(GL_TEXTURE_2D, 1, GL_R32UI, 4, 4, 0);
    bind_image(1, plain, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
    for (int k = 0; k < 3; k++) bind_image(2 + k, textures[k], k == 0 ? 0 : 1, GL_TRUE, 0, GL_READ_ONLY, GL_R32UI);
    glUseProgram(compute_of(sizes));
    dispatch(1, 1, 1);
    const uint32_t measured[20] = {4, 4, 0, 0, 8, 8, 5, 0, 4, 4, 4, 0, 4, 4, 0, 0, 0, 0, 0, 0};
    CHECK(out, 0, 20, measured);

    // RGBA8 stored by an array of images; read by glReadPixels, then as R32UI. Stores outside write nothing.
    GLuint colors[2] = {texture_of(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4, 0), texture_of(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4, 0)};
    bind_image(5, colors[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
    bind_image(6, colors[1], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
    GLuint coloring = compute_of(floats);
    EXPECT(glGetUniformLocation(coloring, "to[1]") == glGetUniformLocation(coloring, "to") + 1);
    glGetUniformiv(coloring, glGetUniformLocation(coloring, "to[1]"), &value);
    EXPECT(value == 6);
    glUseProgram(coloring);
    dispatch(1, 1, 1);
    barrier(GL_ALL_BARRIER_BITS);
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    uint32_t pixels[16];
    const char *plane = "#version 310 es\n"
        "layout(local_size_x = 1) in;\n"
        "layout(r32ui, binding = 1) readonly uniform highp uimage2D from;\n"
        "layout(std430, binding = 0) buffer Out { uint texels[]; };\n"
        "void main() { ivec2 p = ivec2(gl_GlobalInvocationID); texels[p.x + 4 * p.y] = imageLoad(from, p).x; }\n";
    GLuint planar = compute_of(plane);
    for (int k = 0; k < 2; k++) {
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colors[k], 0);
        glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        for (int i = 0; i < 16; i++) {
            const uint32_t x = i % 4, y = i / 4;
            wanted[i] = 0xff070000u | (k ? x << 8 | y : y << 8 | x);
            if (pixels[i] != wanted[i]) { fprintf(stderr, "image %d, pixel %d: %08x, expected %08x\n", k, i, pixels[i], wanted[i]); exit(1); }
        }
        bind_image(1, colors[k], 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
        expect_loaded(planar, 4, 4, 1, __LINE__);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);

    // Texels uploaded before the texture is first an image's stay; drawn on, then sampled.
    GLuint drawn = texture_of(GL_TEXTURE_2D, 1, GL_R32UI, 4, 4, 0);
    uint32_t start[16];
    for (int i = 0; i < 16; i++) start[i] = i;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RED_INTEGER, GL_UNSIGNED_INT, start);
    bind_image(1, drawn, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    glUseProgram(marker);
    glUniform1ui(0, 5);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    barrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    const char *samples[2] = {covering, sampling};
    glUseProgram(program_of(2, stages, samples));
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, drawn);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (int i = 0; i < 16; i++)
        if (pixels[i] != (0xff000000u | (i * 3 + 5))) { fprintf(stderr, "sampled pixel %d: %08x, expected %08x\n", i, pixels[i], 0xff000000u | (i * 3 + 5)); exit(1); }
    NO_ERROR();

    // Queries and errors.
    bind_image(7, textures[1], 1, GL_TRUE, 3, GL_WRITE_ONLY, GL_RGBA8);
    const GLenum names[6] = {GL_IMAGE_BINDING_NAME, GL_IMAGE_BINDING_LEVEL, GL_IMAGE_BINDING_LAYERED, GL_IMAGE_BINDING_LAYER, GL_IMAGE_BINDING_ACCESS, GL_IMAGE_BINDING_FORMAT};
    const GLint states[6] = {(GLint)textures[1], 1, 1, 3, GL_WRITE_ONLY, GL_RGBA8};
    for (int k = 0; k < 6; k++) { glGetIntegeri_v(names[k], 7, &value); EXPECT(value == states[k]); }
    glGetTexParameteriv(GL_TEXTURE_2D, GL_IMAGE_FORMAT_COMPATIBILITY_TYPE, &value);
    EXPECT(value == GL_IMAGE_FORMAT_COMPATIBILITY_BY_SIZE);
    NO_ERROR();
    glGetIntegeri_v(GL_IMAGE_BINDING_NAME, 16, &value);
    ERROR_IS(GL_INVALID_VALUE);
    bind_image(16, plain, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
    ERROR_IS(GL_INVALID_VALUE);
    bind_image(0, plain, -1, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
    ERROR_IS(GL_INVALID_VALUE);
    bind_image(0, 9999, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
    ERROR_IS(GL_INVALID_VALUE);
    bind_image(0, plain, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGB8);
    ERROR_IS(GL_INVALID_VALUE);
    GLuint mutable = 0;
    glGenTextures(1, &mutable);
    glBindTexture(GL_TEXTURE_2D, mutable);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    bind_image(0, mutable, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
    ERROR_IS(GL_INVALID_OPERATION);
    glUseProgram(coloring);
    glUniform1i(glGetUniformLocation(coloring, "to"), 2);
    ERROR_IS(GL_INVALID_OPERATION);
    // A deleted texture leaves its units, which read zeros then.
    bind_image(1, drawn, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
    glDeleteTextures(1, &drawn);
    glGetIntegeri_v(GL_IMAGE_BINDING_NAME, 1, &value);
    EXPECT(value == 0);
    memset(wanted, 0, sizeof wanted);
    expect_loaded(planar, 4, 4, 1, __LINE__);
    atomics();
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, context);
    eglDestroySurface(display, surface);
    EXPECT(eglTerminate(display));
    puts("images: stores and loads of every kind, layers, slices, formats, draws and samplers match");
    return 0;
}
