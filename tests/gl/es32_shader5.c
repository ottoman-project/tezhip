// Tezhip's GL_EXT_gpu_shader5 in an ES 3.1 context, its results read back and checked against values
// computed here: arrays of samplers, images and uniform blocks indexed at run time, through functions too, with an index
// that has side effects; gathers at run-time offsets and textureGatherOffsets; fma; `precise`; and the refusals without it.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define HEAD "#version 310 es\n#extension GL_EXT_gpu_shader5 : require\nprecision highp float; precision highp int; precision highp usampler2D; precision highp uimage2D;\n"
#define OUT "layout(local_size_x = 1) in; layout(std430, binding = 0) buffer Out { uint o[]; };\n"

static PFNGLDISPATCHCOMPUTEPROC dispatch;
static PFNGLMEMORYBARRIERPROC barrier;
static PFNGLBINDIMAGETEXTUREPROC bind_image;

// The program of `count` stages, or 0 when a shader does not compile and `may_fail`.
static GLuint program_of(int count, const GLenum *stages, const char **texts, int may_fail) {
    GLuint program = glCreateProgram();
    char log[4096] = "";
    for (int k = 0; k < count; k++) {
        GLuint shader = glCreateShader(stages[k]);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        GLint status = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        if (!status) {
            glGetShaderInfoLog(shader, sizeof log, NULL, log);
            if (may_fail) return 0;
            fprintf(stderr, "compile failed:\n%s\n%s\n", log, texts[k]);
            exit(1);
        }
        glAttachShader(program, shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n%s\n", log, texts[count - 1]);
        exit(1);
    }
    return program;
}

static GLuint compute_of(const char *text) {
    GLenum stage = GL_COMPUTE_SHADER;
    return program_of(1, &stage, &text, 0);
}

static GLuint out;

static void results(uint32_t *words, int count) {
    barrier(GL_ALL_BARRIER_BITS);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, out);
    const void *mapped = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, count * 4, GL_MAP_READ_BIT);
    EXPECT(mapped);
    memcpy(words, mapped, count * 4);
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    NO_ERROR();
}

#define SAME(got, wanted, k) do { if ((got) != (wanted)) { fprintf(stderr, "%s:%d: value %d is 0x%x, expected 0x%x\n", __FILE__, __LINE__, k, got, wanted); exit(1); } } while (0)

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    EGLint wanted_config[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted_config, &config, 1, &found) && found == 1);
    EGLint context_attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
    EGLint surface_attributes[] = {EGL_WIDTH, 8, EGL_HEIGHT, 8, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surface_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    dispatch = (PFNGLDISPATCHCOMPUTEPROC)eglGetProcAddress("glDispatchCompute");
    barrier = (PFNGLMEMORYBARRIERPROC)eglGetProcAddress("glMemoryBarrier");
    bind_image = (PFNGLBINDIMAGETEXTUREPROC)eglGetProcAddress("glBindImageTexture");
    EXPECT(dispatch && barrier && bind_image);
    EXPECT(strstr((const char *)glGetString(GL_EXTENSIONS), "GL_EXT_gpu_shader5") && strstr((const char *)glGetString(GL_EXTENSIONS), "GL_OES_gpu_shader5"));
    glGenBuffers(1, &out);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, out);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 4096, NULL, GL_DYNAMIC_COPY);
    uint32_t got[256];

    // Five 8 by 8 textures: texel (x, y) of texture t is 1000 t + 8 y + x.
    GLuint textures[5];
    glGenTextures(5, textures);
    for (int t = 0; t < 5; t++) {
        uint32_t texels[64];
        for (int i = 0; i < 64; i++) texels[i] = 1000 * t + i;
        glActiveTexture(GL_TEXTURE0 + t);
        glBindTexture(GL_TEXTURE_2D, textures[t]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 8, 8);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 8, 8, GL_RED_INTEGER, GL_UNSIGNED_INT, texels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    NO_ERROR();

    // Samplers, by a loop's index, a uniform one with a side effect, and through functions taking a sampler and the array.
    GLuint program = compute_of(HEAD OUT "layout(binding = 0) uniform usampler2D s[5]; uniform int first;\n"
        "uint of(usampler2D t, ivec2 at) { return texelFetch(t, at, 0).x; } uint any_of(usampler2D t[5], int i, ivec2 at) { return of(t[i], at); }\n"
        "void main() { for (int i = 0; i < 5; i++) { o[i] = texelFetch(s[i], ivec2(i, 2), 0).x; o[8 + i] = of(s[4 - i], ivec2(3, i)); o[16 + i] = any_of(s, i, ivec2(7, 7)); }\n"
        "int n = first; o[24] = textureLod(s[n++], vec2(0.5 / 8.0), 0.0).x; o[25] = uint(n); o[26] = texelFetch(s[uint(n)], textureSize(s[n], 0) - 1, 0).x; }");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "first"), 2);
    dispatch(1, 1, 1);
    results(got, 32);
    for (uint32_t i = 0; i < 5; i++) {
        SAME(got[i], 1000 * i + 16 + i, i);
        SAME(got[8 + i], 1000 * (4 - i) + 8 * i + 3, i);
        SAME(got[16 + i], 1000 * i + 63, i);
    }
    SAME(got[24], 2000u, 24);
    SAME(got[25], 3u, 25);
    SAME(got[26], 3063u, 26);

    // In a fragment stage, with implicit levels: the index flat across the draw.
    const GLenum stages[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *drawing[2] = {"#version 310 es\nout highp vec2 at; void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1); at = p * 2.0; gl_Position = vec4(p * 4.0 - 1.0, 0, 1); }",
        HEAD "layout(binding = 0) uniform usampler2D s[5]; uniform int index; in vec2 at; out vec4 color; void main() { uint v = texture(s[index], at).x; color = vec4(v / 1000u, v % 1000u, 0, 255) / 255.0; }"};
    program = program_of(2, stages, drawing, 0);
    glUseProgram(program);
    glViewport(0, 0, 8, 8);
    for (int t = 0; t < 5; t++) {
        uint8_t pixels[8 * 8 * 4];
        glUniform1i(glGetUniformLocation(program, "index"), t);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(0, 0, 8, 8, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        NO_ERROR();
        for (int i = 0; i < 64; i++) { SAME(pixels[4 * i], t, i); SAME(pixels[4 * i + 1], i, i); }
    }

    // GLSL ES 1.00's samplers indexed by a loop: textures of (10, 1), (20, 2) and (30, 3) added.
    const char *looping[2] = {"attribute vec4 p; void main() { gl_Position = p; }",
        "precision mediump float; uniform sampler2D s[3]; void main() { vec4 c = vec4(0.0); for (int i = 0; i < 3; i++) c += texture2D(s[i], vec2(0.5)); gl_FragColor = c; }"};
    program = program_of(2, stages, looping, 0);
    glUseProgram(program);
    GLuint colors[3];
    GLint units[3] = {8, 9, 10};
    glGenTextures(3, colors);
    for (int t = 0; t < 3; t++) {
        const uint8_t texel[4] = {10 * (t + 1), t + 1, 0, 85};
        glActiveTexture(GL_TEXTURE0 + units[t]);
        glBindTexture(GL_TEXTURE_2D, colors[t]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, texel);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    }
    glUniform1iv(glGetUniformLocation(program, "s"), 3, units);
    const float triangle[6] = {-1, -1, 3, -1, -1, 3};
    glVertexAttribPointer(glGetAttribLocation(program, "p"), 2, GL_FLOAT, GL_FALSE, 0, triangle);
    glEnableVertexAttribArray(glGetAttribLocation(program, "p"));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    uint8_t pixel[4];
    glReadPixels(5, 5, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    NO_ERROR();
    EXPECT(pixel[0] == 60 && pixel[1] == 6 && pixel[2] == 0 && pixel[3] == 255);
    glDisableVertexAttribArray(glGetAttribLocation(program, "p"));

    // Images: loads and stores.
    GLuint targets[3];
    glGenTextures(3, targets);
    for (int t = 0; t < 3; t++) {
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_2D, targets[t]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 4, 4);
        bind_image(t, targets[t], 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    }
    program = compute_of(HEAD OUT "layout(r32ui, binding = 0) uniform uimage2D m[3]; uniform int first;\n"
        "void main() { for (int i = 0; i < 3; i++) imageStore(m[(i + first) % 3], ivec2(i, 1), uvec4(70 + i)); memoryBarrierImage();\n"
        "for (int i = 0; i < 9; i++) o[i] = imageLoad(m[i / 3], ivec2(i % 3, 1)).x; o[9] = uint(imageSize(m[first]).y); }");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "first"), 1);
    dispatch(1, 1, 1);
    results(got, 10);
    for (int i = 0; i < 9; i++) SAME(got[i], i / 3 == (i % 3 + 1) % 3 ? 70u + i % 3 : 0u, i);
    SAME(got[9], 4u, 9);

    // Uniform blocks: members, arrays in them and matrices, of an element a loop picks.
    GLuint blocks[4];
    glGenBuffers(4, blocks);
    for (int b = 0; b < 4; b++) {
        float values[4 + 16 + 16];
        for (int i = 0; i < 36; i++) values[i] = 100.0f * b + i;
        glBindBufferBase(GL_UNIFORM_BUFFER, b, blocks[b]);
        glBufferData(GL_UNIFORM_BUFFER, sizeof values, values, GL_STATIC_DRAW);
    }
    program = compute_of(HEAD OUT "layout(std140, binding = 0) uniform B { vec4 v; vec4 a[4]; mat4 m; } b[4];\n"
        "void main() { for (int i = 0; i < 4; i++) { o[i] = uint(b[i].v.z); o[4 + i] = uint(b[3 - i].a[i].y); o[8 + i] = uint((b[i].m * vec4(0, 1, 0, 0)).x); o[12 + i] = uint(b[i].m[i][2]); } }");
    glUseProgram(program);
    dispatch(1, 1, 1);
    results(got, 16);
    for (uint32_t i = 0; i < 4; i++) {
        SAME(got[i], 100 * i + 2, i);
        SAME(got[4 + i], 100 * (3 - i) + 4 + 4 * i + 1, i);
        SAME(got[8 + i], 100 * i + 24, i);
        SAME(got[12 + i], 100 * i + 20 + 4 * i + 2, i);
    }

    // Gathers around texel (3, 3)'s corner (4, 4) at run-time offsets, and each of four offsets' texel (3, 3) + offset.
    program = compute_of(HEAD OUT "layout(binding = 0) uniform usampler2D s[5]; uniform ivec2 offset;\n"
        "void main() { const ivec2 offsets[4] = ivec2[4](ivec2(0), ivec2(-2, 1), ivec2(3, -3), ivec2(1, 2)); int which = offset.y + 2;\n"
        "uvec4 a = textureGatherOffset(s[1], vec2(0.5), offset), b = textureGatherOffsets(s[which], vec2(0.5), offsets), c = textureGatherOffsets(s[0], vec2(0.5), offsets, 3);\n"
        "for (int i = 0; i < 4; i++) { o[i] = a[i]; o[4 + i] = b[i]; o[8 + i] = c[i]; } }");
    glUseProgram(program);
    glUniform2i(glGetUniformLocation(program, "offset"), -3, 2);
    dispatch(1, 1, 1);
    results(got, 12);
    const int corners[4][2] = {{3, 4}, {4, 4}, {4, 3}, {3, 3}}, offsets[4][2] = {{0, 0}, {-2, 1}, {3, -3}, {1, 2}};
    for (int i = 0; i < 4; i++) {
        SAME(got[i], 1000u + 8 * (corners[i][1] + 2) + corners[i][0] - 3, i);
        SAME(got[4 + i], 4000u + 8 * (3 + offsets[i][1]) + 3 + offsets[i][0], i);
        SAME(got[8 + i], 1u, i);
    }

    // fma rounds once; `precise` keeps a sum's order (its declaration, a redeclaration and a parameter).
    program = compute_of(HEAD OUT "uniform vec3 v; uniform vec4 w; float sum(precise in vec4 p) { precise float r; r = (p.x + p.y) + (p.z + p.w); return r; }\n"
        "void main() { o[0] = floatBitsToUint(fma(v.x, v.y, v.z)); o[1] = floatBitsToUint(fma(vec2(v.x), vec2(v.y), vec2(v.z)).y); float r; precise r; r = (w.x + w.y) - w.x; o[2] = floatBitsToUint(r);\n"
        "precise vec2 q = w.xy * v.xy + w.zw; o[3] = floatBitsToUint(q.y); o[4] = floatBitsToUint(sum(w)); }");
    glUseProgram(program);
    const float x = 1.0f + 0x1p-12f, y = 1.0f - 0x1p-12f, z = -1.0f, big = 16777216.0f, small = 1.5f;
    glUniform3f(glGetUniformLocation(program, "v"), x, y, z);
    glUniform4f(glGetUniformLocation(program, "w"), big, small, -big, 0.25f);
    dispatch(1, 1, 1);
    results(got, 5);
    volatile float total = big + small, back = total - big, product = small * y, both = product + 0.25f, right = -big + 0.25f, whole = total + right;
    const float expected[5] = {fmaf(x, y, z), fmaf(x, y, z), back, both, whole};
    EXPECT(expected[0] != 0);
    for (int i = 0; i < 5; i++) {
        uint32_t bits;
        memcpy(&bits, &expected[i], 4);
        SAME(got[i], bits, i);
    }

    // Refused without the extension.
    const char *refused[7] = {"layout(binding = 0) uniform usampler2D s[5]; uniform int i; void main() { o[0] = texelFetch(s[i], ivec2(0), 0).x; }",
        "layout(r32ui, binding = 0) uniform uimage2D m[3]; uniform int i; void main() { o[0] = imageLoad(m[i], ivec2(0)).x; }",
        "layout(binding = 0) uniform B { uint v; } b[4]; uniform int i; void main() { o[0] = b[i].v; }",
        "layout(binding = 0) uniform usampler2D s; uniform ivec2 i; void main() { o[0] = textureGatherOffset(s, vec2(0), i).x; }",
        "uniform float f; void main() { o[0] = uint(fma(f, f, f)); }", "uniform float f; void main() { precise float g = f; o[0] = uint(g); }",
        "layout(std430, binding = 1) buffer B { uint v; } b[2]; uniform int i; void main() { o[0] = b[i].v; }"};
    for (int k = 0; k < 14; k++) {
        char text[2048];
        snprintf(text, sizeof text, "%s%s%s", k < 7 ? "#version 310 es\nprecision highp float; precision highp int; precision highp usampler2D; precision highp uimage2D;\n" : HEAD, OUT, refused[k % 7]);
        const char *one = text;
        const GLenum stage = GL_COMPUTE_SHADER;
        GLuint made = program_of(1, &stage, &one, 1);
        // (Storage blocks are indexed by constants with it too.)
        if ((made != 0) != (k >= 7 && k != 13)) { fprintf(stderr, "refusal %d: made %u\n", k, made); exit(1); }
    }
    NO_ERROR();
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, context);
    eglDestroySurface(display, surface);
    EXPECT(eglTerminate(display));
    puts("gpu_shader5: run-time indices, gathers, fma and precise match");
    return 0;
}
