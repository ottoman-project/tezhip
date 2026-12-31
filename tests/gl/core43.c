// GL 4.3: what KHR-GL43 leaves, or tests apart: texture views, drawn into and blitted from, buffers' clears,
// indirect multi draws over strides, the format queries, storage blocks picked by a variable, programs of several shaders a
// stage, compute stages' uniform initializers, long attributes' formats, depth mipmaps and texels kept bit for bit.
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
PROC(void, glTextureView, GLuint, GLenum, GLuint, GLenum, GLuint, GLuint, GLuint, GLuint);
PROC(void, glClearBufferData, GLenum, GLenum, GLenum, GLenum, const void *);
PROC(void, glClearBufferSubData, GLenum, GLenum, GLintptr, GLsizeiptr, GLenum, GLenum, const void *);
PROC(void, glInvalidateBufferData, GLuint);
PROC(void, glInvalidateBufferSubData, GLuint, GLintptr, GLsizeiptr);
PROC(void, glInvalidateTexImage, GLuint, GLint);
PROC(void, glMultiDrawArraysIndirect, GLenum, const void *, GLsizei, GLsizei);
PROC(void, glMultiDrawElementsIndirect, GLenum, GLenum, const void *, GLsizei, GLsizei);
PROC(void, glGetInternalformati64v, GLenum, GLenum, GLenum, GLsizei, GLint64 *);
PROC(void, glShaderStorageBlockBinding, GLuint, GLuint, GLuint);
PROC(void, glVertexAttribLFormat, GLuint, GLint, GLenum, GLuint);
PROC(void, glBeginConditionalRender, GLuint, GLenum);
PROC(void, glEndConditionalRender, void);
PROC(void, glGetQueryObjectiv, GLuint, GLenum, GLint *);
#define GL_DOUBLE 0x140A
#define GL_FRAMEBUFFER_SRGB 0x8DB9
#define GL_SAMPLES_PASSED 0x8914
#define GL_QUERY_WAIT 0x8E13
#define GL_TEXTURE_VIEW_MIN_LEVEL 0x82DB
#define GL_TEXTURE_VIEW_NUM_LEVELS 0x82DC
#define GL_TEXTURE_VIEW_MIN_LAYER 0x82DD
#define GL_TEXTURE_VIEW_NUM_LAYERS 0x82DE
#define GL_INTERNALFORMAT_SUPPORTED 0x826F
#define GL_INTERNALFORMAT_RED_SIZE 0x8271
#define GL_MAX_WIDTH 0x827E
#define GL_COLOR_RENDERABLE 0x8286
#define GL_FULL_SUPPORT 0x82B7
#define GL_SHADER_IMAGE_STORE 0x82A5
#define GL_VIEW_COMPATIBILITY_CLASS 0x82B6
#define GL_VIEW_CLASS_32_BITS 0x82C8
#define GL_VERTEX_ATTRIB_ARRAY_LONG 0x874E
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

static const char *whole = "#version 430 core\n"
    "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }";

static GLuint compute_of(int count, const char *const *texts) {
    GLuint program = glCreateProgram();
    GLint status = 0;
    char log[4096] = "";
    for (int k = 0; k < count; k++) {
        GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        if (!status) { fprintf(stderr, "compile failed:\n%s\n%s\n", log, texts[k]); exit(1); }
        glAttachShader(program, shader);
    }
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (!status) { fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    return program;
}

static void nearest(GLenum target) {
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

// An RGBA8 array's layers and levels of colors of their own, 10 * layer + 100 * level in red.
static GLuint layered(GLenum target, int layers, int side, int levels) {
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(target, texture);
    if (target == GL_TEXTURE_CUBE_MAP) glTexStorage2D(target, levels, GL_RGBA8, side, side);
    else glTexStorage3D(target, levels, GL_RGBA8, side, side, layers);
    nearest(target);
    for (int level = 0; level < levels; level++) for (int layer = 0; layer < layers; layer++) {
        uint8_t texels[64 * 4];
        const int w = side >> level;
        for (int k = 0; k < w * w; k++) { uint8_t *p = texels + 4 * k; p[0] = (uint8_t)(10 * layer + 100 * level); p[1] = 0; p[2] = 255; p[3] = 255; }
        if (target == GL_TEXTURE_CUBE_MAP) glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + layer, level, 0, 0, w, w, GL_RGBA, GL_UNSIGNED_BYTE, texels);
        else glTexSubImage3D(target, level, 0, 0, layer, w, w, 1, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    }
    NO_ERROR();
    return texture;
}

// Views: another format of one class, a layer and level of an array, drawn into and read through each other, their parent
// deleted; a blit out of a view's framebuffer; what is refused.
static void views(void) {
    GLuint array = layered(GL_TEXTURE_2D_ARRAY, 4, 8, 2), view, uints, framebuffer, bad;
    glGenTextures(1, &view);
    glTextureView(view, GL_TEXTURE_2D, array, GL_RGBA8, 1, 1, 2, 1);
    glGenTextures(1, &uints);
    glTextureView(uints, GL_TEXTURE_2D, array, GL_R32UI, 0, 2, 3, 1);
    NO_ERROR();
    GLint v = 0;
    glBindTexture(GL_TEXTURE_2D, view);
    nearest(GL_TEXTURE_2D);
    const GLenum names[4] = {GL_TEXTURE_VIEW_MIN_LEVEL, GL_TEXTURE_VIEW_NUM_LEVELS, GL_TEXTURE_VIEW_MIN_LAYER, GL_TEXTURE_VIEW_NUM_LAYERS};
    const int wanted[4] = {1, 1, 2, 1};
    for (int k = 0; k < 4; k++) { glGetTexParameteriv(GL_TEXTURE_2D, names[k], &v); EXPECT(v == wanted[k]); }
    GLuint show = program_of(whole, NULL, NULL, NULL, "#version 430 core\nuniform sampler2D s; out vec4 o; void main() { o = texelFetch(s, ivec2(0), 0); }", NULL);
    glUseProgram(show);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(3, 3, 120, 0, 255, __LINE__);
    // Bits written as an integer, read as a color of the array.
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, uints, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    const GLuint bits[4] = {0xff204060u, 0, 0, 0};
    glClearBufferuiv(GL_COLOR, 0, bits);
    GLuint word[4] = {0};
    glReadPixels(1, 1, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, word);
    NO_ERROR();
    EXPECT(word[0] == bits[0]);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, array, 0, 3);
    pixel_is(1, 1, 0x60, 0x40, 0x20, __LINE__);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, array, 0, 2);
    pixel_is(1, 1, 20, 0, 255, __LINE__);
    // An sRGB view's texels blit as they are, and with GL_FRAMEBUFFER_SRGB decoded, to a target that does not encode.
    GLuint encoded;
    glGenTextures(1, &encoded);
    glTextureView(encoded, GL_TEXTURE_2D, array, GL_SRGB8_ALPHA8, 0, 1, 3, 1);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, encoded, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, 8, 8, 8, 8, 16, 16, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glEnable(GL_FRAMEBUFFER_SRGB);
    glBlitFramebuffer(0, 0, 8, 8, 0, 0, 8, 8, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glDisable(GL_FRAMEBUFFER_SRGB);
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    // (0x60, 0x40, 0x20 decoded: 0.117, 0.0513, 0.0144.)
    pixel_is(2, 2, 30, 13, 4, __LINE__);
    pixel_is(10, 10, 0x60, 0x40, 0x20, __LINE__);
    // Integers through a view of colors, into another layer's.
    GLuint others;
    glGenTextures(1, &others);
    glTextureView(others, GL_TEXTURE_2D, array, GL_R32UI, 0, 1, 0, 1);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, uints, 0);
    GLuint into;
    glGenFramebuffers(1, &into);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, into);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, others, 0);
    glBlitFramebuffer(0, 0, 4, 4, 0, 0, 8, 8, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, into);
    glReadPixels(7, 7, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, word);
    EXPECT(word[0] == bits[0]);
    // Both sides sRGB, scaled with a linear filter: averaged as stored, or decoded.
    GLuint pair[2];
    glGenTextures(2, pair);
    const uint32_t half[2] = {0xff000000u, 0xffffffffu};
    for (int k = 0; k < 2; k++) {
        glBindTexture(GL_TEXTURE_2D, pair[k]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_SRGB8_ALPHA8, 2 - k, 1);
    }
    glBindTexture(GL_TEXTURE_2D, pair[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, half);
    for (int on = 0; on < 2; on++) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, pair[0], 0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, into);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, pair[1], 0);
        if (on) glEnable(GL_FRAMEBUFFER_SRGB);
        glBlitFramebuffer(0, 0, 2, 1, 0, 0, 1, 1, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glDisable(GL_FRAMEBUFFER_SRGB);
        NO_ERROR();
        glBindFramebuffer(GL_FRAMEBUFFER, into);
        pixel_is(0, 0, on ? 188 : 128, on ? 188 : 128, on ? 188 : 128, __LINE__ * 100 + on);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &into);
    glDeleteTextures(2, pair);
    // The views outlive their parent.
    glDeleteTextures(1, &array);
    glBindTexture(GL_TEXTURE_2D, view);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(3, 3, 120, 0, 255, __LINE__);
    glGenTextures(1, &bad);
    glTextureView(bad, GL_TEXTURE_2D, view, GL_RGBA16F, 0, 1, 0, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    glTextureView(bad, GL_TEXTURE_3D, view, GL_RGBA8, 0, 1, 0, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    glTextureView(bad, GL_TEXTURE_2D, view, GL_RGBA8, 1, 1, 0, 1);
    ERROR_IS(GL_INVALID_VALUE);
    glInvalidateTexImage(view, 0);
    NO_ERROR();
    glDeleteFramebuffers(1, &framebuffer);
}

// Every face of cube views of an array from a layer on, and of cubes, near the faces' corners too.
static void cube_views(void) {
    const char *cube = "#version 430 core\nuniform samplerCube s; uniform int face; uniform float lod; out vec4 o; void main() {\n"
        "vec2 u = vec2(gl_FragCoord.x, 32.0 - gl_FragCoord.y) / 32.0; vec3 d;\n"
        "switch (face) { case 0: d = vec3(1, u); break; case 1: d = vec3(-1, u); break; case 2: d = vec3(u.x, 1, u.y); break;\n"
        "case 3: d = vec3(u.x, -1, u.y); break; case 4: d = vec3(u, 1); break; default: d = vec3(u, -1); }\n"
        "o = textureLod(s, normalize(d), lod); }";
    char arrayed[1200];
    snprintf(arrayed, sizeof arrayed, "%s", cube);
    char *at = strstr(arrayed, "samplerCube s");
    memmove(at + 16 + 1, at + 11, strlen(at + 11) + 1);
    memcpy(at, "samplerCubeArray ", 17);
    at = strstr(arrayed, "normalize(d), lod)");
    snprintf(at, sizeof arrayed - (size_t)(at - arrayed), "vec4(normalize(d), 0), lod); }");
    for (int parent = 0; parent < 3; parent++) for (int as = 0; as < 2; as++) {
        const GLenum kinds[3] = {GL_TEXTURE_2D_ARRAY, GL_TEXTURE_CUBE_MAP, GL_TEXTURE_CUBE_MAP_ARRAY};
        GLuint from = layered(kinds[parent], parent == 1 ? 6 : 12, 4, 2), view;
        const int first = parent == 1 ? 0 : 1;
        const GLenum target = as ? GL_TEXTURE_CUBE_MAP_ARRAY : GL_TEXTURE_CUBE_MAP;
        glGenTextures(1, &view);
        glTextureView(view, target, from, GL_RGBA8, 0, 2, (GLuint)first, 6);
        glBindTexture(target, view);
        nearest(target);
        NO_ERROR();
        GLuint program = program_of(whole, NULL, NULL, NULL, as ? arrayed : cube, NULL);
        glUseProgram(program);
        for (int face = 0; face < 6; face++) for (int level = 0; level < 2; level++) {
            glUniform1i(glGetUniformLocation(program, "face"), face);
            glUniform1f(glGetUniformLocation(program, "lod"), (float)level);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            for (int k = 0; k < 9; k++) pixel_is(k % 3 * 15, k / 3 * 15, 10 * (first + face) + 100 * level, 0, 255, __LINE__ * 100 + parent * 10 + as);
        }
        glDeleteProgram(program);
        glDeleteTextures(1, &view);
        glDeleteTextures(1, &from);
    }
}

static void buffer_clears(void) {
    GLuint buffer = buffer_of(GL_COPY_WRITE_BUFFER, 64, NULL);
    const GLuint value = 0x01020304;
    glClearBufferData(GL_COPY_WRITE_BUFFER, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, &value);
    const float half[4] = {0.5f, 1, 0, 1};
    glClearBufferSubData(GL_COPY_WRITE_BUFFER, GL_RGBA8, 16, 8, GL_RGBA, GL_FLOAT, half);
    NO_ERROR();
    EXPECT(word_of(GL_COPY_WRITE_BUFFER, buffer, 3) == value && word_of(GL_COPY_WRITE_BUFFER, buffer, 6) == value);
    const uint32_t rgba = word_of(GL_COPY_WRITE_BUFFER, buffer, 5);
    EXPECT(rgba == 0xff00ff80u || rgba == 0xff00ff7fu);
    glClearBufferSubData(GL_COPY_WRITE_BUFFER, GL_R32UI, 60, 4, GL_RED_INTEGER, GL_UNSIGNED_INT, NULL);
    EXPECT(word_of(GL_COPY_WRITE_BUFFER, buffer, 15) == 0 && word_of(GL_COPY_WRITE_BUFFER, buffer, 14) == value);
    glClearBufferSubData(GL_COPY_WRITE_BUFFER, GL_R32UI, 2, 4, GL_RED_INTEGER, GL_UNSIGNED_INT, &value);
    ERROR_IS(GL_INVALID_VALUE);
    glClearBufferSubData(GL_COPY_WRITE_BUFFER, GL_R32UI, 64, 4, GL_RED_INTEGER, GL_UNSIGNED_INT, &value);
    ERROR_IS(GL_INVALID_VALUE);
    glClearBufferData(GL_COPY_WRITE_BUFFER, GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE, &value);
    ERROR_IS(GL_INVALID_ENUM);
    glInvalidateBufferSubData(buffer, 0, 16);
    glInvalidateBufferData(buffer);
    NO_ERROR();
    glInvalidateBufferSubData(buffer, 0, 65);
    ERROR_IS(GL_INVALID_VALUE);
    glDeleteBuffers(1, &buffer);
}

// Four points of two indirect multi draws, their commands a stride apart.
static void multi_draws(void) {
    GLuint program = program_of("#version 430 core\nlayout(location = 0) in float x;\n"
        "void main() { gl_Position = vec4((vec2(x, 0) * 2.0 + 1.5) / 16.0 - 1.0, 0, 1); }", NULL, NULL, NULL,
        "#version 430 core\nout vec4 o; void main() { o = vec4(0, 1, 0, 1); }", NULL);
    const float xs[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    const uint16_t indices[4] = {1, 2, 3, 4};
    GLuint corners = buffer_of(GL_ARRAY_BUFFER, sizeof xs, xs), elements = buffer_of(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices), commands;
    glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glUseProgram(program);
    const uint32_t arrays[12] = {1, 1, 0, 0, 99, 99, 2, 1, 4, 0, 99, 99}, indexed[10] = {1, 1, 0, 0, 0, 2, 1, 2, 3, 0};
    for (int how = 0; how < 2; how++) {
        glClear(GL_COLOR_BUFFER_BIT);
        commands = buffer_of(GL_DRAW_INDIRECT_BUFFER, how ? sizeof indexed : sizeof arrays, how ? indexed : arrays);
        if (how) glMultiDrawElementsIndirect(GL_POINTS, GL_UNSIGNED_SHORT, NULL, 2, 0);
        else glMultiDrawArraysIndirect(GL_POINTS, NULL, 2, 24);
        NO_ERROR();
        const int drawn = how ? 1 << 1 | 1 << 6 | 1 << 7 : 1 | 1 << 4 | 1 << 5;
        for (int k = 0; k < 8; k++) pixel_is(2 * k + 1, 1, 0, drawn >> k & 1 ? 255 : 0, 0, __LINE__ * 100 + how);
        glMultiDrawArraysIndirect(GL_POINTS, NULL, 2, 6);
        ERROR_IS(GL_INVALID_VALUE);
        glMultiDrawArraysIndirect(GL_POINTS, NULL, 9, 0);
        ERROR_IS(GL_INVALID_OPERATION);
        glDeleteBuffers(1, &commands);
    }
    glDisableVertexAttribArray(0);
    glDeleteBuffers(1, &corners);
    glDeleteBuffers(1, &elements);
}

static GLint64 format_of(GLenum target, GLenum format, GLenum name) {
    GLint64 v = -1;
    glGetInternalformati64v(target, format, name, 1, &v);
    NO_ERROR();
    return v;
}

static void format_queries(void) {
    EXPECT(format_of(GL_TEXTURE_2D, GL_RGBA8, GL_INTERNALFORMAT_SUPPORTED) == 1);
    EXPECT(format_of(GL_TEXTURE_2D, GL_RGB10_A2, GL_INTERNALFORMAT_RED_SIZE) == 10);
    EXPECT(format_of(GL_TEXTURE_2D, GL_RGBA8, GL_MAX_WIDTH) >= 16384);
    EXPECT(format_of(GL_TEXTURE_2D, GL_RGBA8, GL_COLOR_RENDERABLE) == 1);
    EXPECT(format_of(GL_TEXTURE_2D, GL_DEPTH_COMPONENT24, GL_COLOR_RENDERABLE) == 0);
    EXPECT(format_of(GL_TEXTURE_2D, GL_R32UI, GL_SHADER_IMAGE_STORE) == GL_FULL_SUPPORT);
    EXPECT(format_of(GL_TEXTURE_2D, GL_RGB9_E5, GL_SHADER_IMAGE_STORE) == 0);
    EXPECT(format_of(GL_TEXTURE_2D, GL_RG16F, GL_VIEW_COMPATIBILITY_CLASS) == GL_VIEW_CLASS_32_BITS);
    // A format the target does not take answers no, without an error.
    EXPECT(format_of(GL_TEXTURE_3D, GL_DEPTH_COMPONENT24, GL_INTERNALFORMAT_SUPPORTED) == 0);
    GLint64 v = 0;
    glGetInternalformati64v(GL_ARRAY_BUFFER, GL_RGBA8, GL_INTERNALFORMAT_SUPPORTED, 1, &v);
    ERROR_IS(GL_INVALID_ENUM);
    glGetInternalformati64v(GL_TEXTURE_2D, GL_RGBA8, GL_ARRAY_BUFFER, 1, &v);
    ERROR_IS(GL_INVALID_ENUM);
}

// Blocks of an array picked by a variable and bound by glShaderStorageBlockBinding, atomics on them, and an array without a
// size before the last member.
static void storage_blocks(void) {
    const char *text = "#version 430 core\nlayout(local_size_x = 1) in;\nlayout(std430) buffer B { uint head[]; uint sum; uint tail[]; } b[3];\n"
        "uniform int which;\nvoid main() { b[which].head[2] = 7u; atomicAdd(b[which].sum, 5u); b[which].tail[1] = uint(b[which].tail.length()); }";
    GLuint program = compute_of(1, &text), buffers[3];
    const uint32_t zero[8] = {0};
    for (int k = 0; k < 3; k++) {
        char name[8];
        snprintf(name, sizeof name, "B[%d]", k);
        const GLuint index = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, name);
        EXPECT(index != GL_INVALID_INDEX);
        glShaderStorageBlockBinding(program, index, (GLuint)(5 + k));
        buffers[k] = buffer_of(GL_SHADER_STORAGE_BUFFER, sizeof zero, zero);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, (GLuint)(5 + k), buffers[k]);
    }
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "which"), 1);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    NO_ERROR();
    EXPECT(word_of(GL_SHADER_STORAGE_BUFFER, buffers[1], 2) == 7 && word_of(GL_SHADER_STORAGE_BUFFER, buffers[1], 3) == 5);
    EXPECT(word_of(GL_SHADER_STORAGE_BUFFER, buffers[1], 5) == 4);
    EXPECT(word_of(GL_SHADER_STORAGE_BUFFER, buffers[0], 3) == 0 && word_of(GL_SHADER_STORAGE_BUFFER, buffers[2], 3) == 0);
    glDeleteBuffers(3, buffers);
}

// A program of three compute shaders, one detached and another in its place.
static void several_shaders(void) {
    const char *texts[3] = {"#version 430 core\nlayout(local_size_x = 1) in;\nlayout(std430, binding = 0) buffer B { uint x; };\nuint value(); void main() { x = value(); }",
        "#version 430 core\nlayout(local_size_x = 1) in;\nuint more(); uint value() { return more() + 1u; }", "#version 430 core\nuint more() { return 41u; }"};
    GLuint program = compute_of(3, texts), attached[4], buffer = buffer_of(GL_SHADER_STORAGE_BUFFER, 4, NULL);
    GLsizei count = 0;
    GLint number = 0;
    glGetProgramiv(program, GL_ATTACHED_SHADERS, &number);
    glGetAttachedShaders(program, 4, &count, attached);
    EXPECT(number == 3 && count == 3);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
    glUseProgram(program);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    EXPECT(word_of(GL_SHADER_STORAGE_BUFFER, buffer, 0) == 42);
    glAttachShader(program, attached[1]);
    ERROR_IS(GL_INVALID_OPERATION);
    // The first gives its place to the next, and without main nothing links.
    glDetachShader(program, attached[0]);
    NO_ERROR();
    glGetAttachedShaders(program, 4, &count, attached);
    EXPECT(count == 2);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &number);
    EXPECT(!number);
    glUseProgram(0);
    glGetError();
    glDeleteBuffers(1, &buffer);
}

// A compute stage's uniform initializers, and dispatches conditional rendering discards.
static void compute_defaults(void) {
    const char *text = "#version 430 core\nlayout(local_size_x = 1) in;\nuniform uint step = 3u; uniform vec2 pair[2] = vec2[2](vec2(1, 2), vec2(3, 4));\n"
        "layout(std430, binding = 0) buffer B { uint x; }; void main() { x += step * uint(pair[1].y); }";
    GLuint program = compute_of(1, &text), query;
    const uint32_t zero = 0;
    GLuint buffer = buffer_of(GL_SHADER_STORAGE_BUFFER, 4, &zero);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
    glUseProgram(program);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    glGenQueries(1, &query);
    glBeginQuery(GL_SAMPLES_PASSED, query);
    glEndQuery(GL_SAMPLES_PASSED);
    glBeginConditionalRender(query, GL_QUERY_WAIT);
    glDispatchCompute(1, 1, 1);
    glEndConditionalRender();
    NO_ERROR();
    EXPECT(word_of(GL_SHADER_STORAGE_BUFFER, buffer, 0) == 12);
    glDeleteQueries(1, &query);
    glDeleteBuffers(1, &buffer);
}

static void long_formats(void) {
    GLuint program = program_of("#version 430 core\nlayout(location = 0) in dvec2 p; void main() { gl_Position = vec4(p, 0, 1); }", NULL, NULL, NULL,
        "#version 430 core\nout vec4 o; void main() { o = vec4(1, 0, 0, 1); }", NULL);
    const double corners[8] = {9, 9, -1, -1, 3, -1, -1, 3};
    GLuint buffer = buffer_of(GL_ARRAY_BUFFER, sizeof corners, corners);
    glVertexAttribLFormat(0, 2, GL_DOUBLE, 0);
    glVertexAttribBinding(0, 3);
    glBindVertexBuffer(3, buffer, 16, 16);
    glEnableVertexAttribArray(0);
    GLint v = 0;
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_LONG, &v);
    EXPECT(v == 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    NO_ERROR();
    pixel_is(16, 16, 255, 0, 0, __LINE__);
    // Bytes of BGRA, which must be normalized.
    glVertexAttribFormat(1, 0x80E1, GL_UNSIGNED_BYTE, GL_TRUE, 0);
    NO_ERROR();
    glVertexAttribFormat(1, 0x80E1, GL_UNSIGNED_BYTE, GL_FALSE, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glDisableVertexAttribArray(0);
    glDeleteBuffers(1, &buffer);
}

static void depth_mipmaps(void) {
    const GLenum formats[3] = {GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT32F, GL_DEPTH24_STENCIL8};
    for (int k = 0; k < 3; k++) {
        GLuint texture, framebuffer;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexStorage2D(GL_TEXTURE_2D, 4, formats[k], 8, 8);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, k == 2 ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, texture, 0);
        glClearDepthf(0.25f);
        glClear(GL_DEPTH_BUFFER_BIT);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glGenerateMipmap(GL_TEXTURE_2D);
        NO_ERROR();
        float depth = 0;
        glGetTexImage(GL_TEXTURE_2D, 3, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
        NO_ERROR();
        EXPECT(depth > 0.2499f && depth < 0.2501f);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(1, &texture);
    }
    glClearDepthf(1);
}

// RGB9_E5 texels not normalized stay the bits they were, through a copy too.
static void shared_exponents(void) {
    uint32_t in[64], out[64];
    for (int k = 0; k < 64; k++) in[k] = 0xf8fc4000u;
    GLuint textures[2];
    glGenTextures(2, textures);
    for (int k = 0; k < 2; k++) {
        glBindTexture(GL_TEXTURE_2D, textures[k]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGB9_E5, 8, 8);
    }
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 8, 8, GL_RGB, GL_UNSIGNED_INT_5_9_9_9_REV, in);
    glCopyImageSubData(textures[0], GL_TEXTURE_2D, 0, 0, 0, 0, textures[1], GL_TEXTURE_2D, 0, 0, 0, 0, 8, 8, 1);
    for (int k = 0; k < 2; k++) {
        glBindTexture(GL_TEXTURE_2D, textures[k]);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGB, GL_UNSIGNED_INT_5_9_9_9_REV, out);
        NO_ERROR();
        if (memcmp(in, out, sizeof in)) { fprintf(stderr, "texture %d: %08x, expected %08x\n", k, out[0], in[0]); exit(1); }
    }
    glDeleteTextures(2, textures);
}

// One part alone by its number.
// Draws that transform feedback captures while they rasterize, or discard: their vertex stage writes a counter, a buffer and an
// image once a vertex, those of primitives past the feedback buffer's end too. (Metal's capture runs the stage before the draw.)
static void captured_writes(void) {
    const char *target = getenv("TEZHIP_GL_TARGET");
    if (target && strcmp(target, "vulkan") == 0) return;
    const char *vs = "#version 430 core\n"
        "layout(binding = 0) uniform atomic_uint count; layout(std430, binding = 1) buffer Notes { uint notes[]; };\n"
        "layout(binding = 2, r32ui) uniform uimage2D marks; out uint got; flat out float shade;\n"
        "void note(int v) { atomicAdd(notes[v], 1u); imageAtomicAdd(marks, ivec2(v, 0), 2u); }\n"
        "void main() { got = atomicCounterIncrement(count); note(gl_VertexID); notes[gl_VertexID + 16] = uint(gl_VertexID) * 3u;\n"
        "  int v = gl_VertexID % 3; shade = 0.5; gl_PointSize = 1.0; gl_Position = vec4(vec2(v & 1, v >> 1) * 4.0 - 1.0, 0, 1); }";
    // The other draws by the counter's result, which only running the stage gives.
    const char *shown = "#version 430 core\n"
        "layout(binding = 0) uniform atomic_uint count; out uint got; flat out float shade;\n"
        "void main() { got = atomicCounterIncrement(count); shade = got < 100u ? 0.5 : 0.0; gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }";
    const char *fs = "#version 430 core\nflat in float shade; out vec4 c; void main() { c = vec4(shade, 1, 0, 1); }";
    GLuint programs[2] = {program_of(vs, NULL, NULL, NULL, fs, "got"), program_of(shown, NULL, NULL, NULL, fs, "got")};
    GLuint image;
    glGenTextures(1, &image);
    glBindTexture(GL_TEXTURE_2D, image);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, 6, 1);
    glBindImageTexture(2, image, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    GLuint framebuffer;
    glGenFramebuffers(1, &framebuffer);
    // 0 triangles drawn; 1 discarded; 2 and 3 the same with room for one triangle of two; 4 points.
    for (int k = 0; k < 5; k++) {
        const uint32_t zeros[32] = {0};
        glBindTexture(GL_TEXTURE_2D, image);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 6, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, zeros);
        GLuint count = buffer_of(GL_ATOMIC_COUNTER_BUFFER, 4, zeros), notes = buffer_of(GL_SHADER_STORAGE_BUFFER, sizeof zeros, zeros);
        const int room = k == 2 || k == 3 ? 3 : 6, discards = k == 1 || k == 3;
        GLuint caught = buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, 4 * (size_t)room, zeros);
        glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 0, count);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, notes);
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, caught);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(programs[0]);
        if (discards) glEnable(GL_RASTERIZER_DISCARD);
        glBeginTransformFeedback(k == 4 ? GL_POINTS : GL_TRIANGLES);
        glDrawArrays(k == 4 ? GL_POINTS : GL_TRIANGLES, 0, 6);
        glEndTransformFeedback();
        glDisable(GL_RASTERIZER_DISCARD);
        glMemoryBarrier(GL_ALL_BARRIER_BITS);
        NO_ERROR();
        if (k != 4) pixel_is(SIZE / 2, SIZE / 2, discards ? 0 : 128, discards ? 0 : 255, 0, __LINE__);
        EXPECT(word_of(GL_ATOMIC_COUNTER_BUFFER, count, 0) == 6);
        uint32_t row[6], seen = 0;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image, 0);
        glReadPixels(0, 0, 6, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, row);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        for (int v = 0; v < 6; v++) EXPECT(word_of(GL_SHADER_STORAGE_BUFFER, notes, v) == 1 && word_of(GL_SHADER_STORAGE_BUFFER, notes, v + 16) == (uint32_t)v * 3 && row[v] == 2);
        // Each captured result its own.
        for (int v = 0; v < room; v++) {
            uint32_t got = word_of(GL_TRANSFORM_FEEDBACK_BUFFER, caught, v);
            EXPECT(got < 6 && !(seen & (1u << got)));
            seen |= 1u << got;
        }
        NO_ERROR();
    }
    GLuint count = buffer_of(GL_ATOMIC_COUNTER_BUFFER, 4, NULL), caught = buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, 12, NULL);
    const uint32_t zero = 0;
    glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 0, count);
    glBufferSubData(GL_ATOMIC_COUNTER_BUFFER, 0, 4, &zero);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, caught);
    glUseProgram(programs[1]);
    glClear(GL_COLOR_BUFFER_BIT);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEndTransformFeedback();
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    pixel_is(SIZE / 2, SIZE / 2, 128, 255, 0, __LINE__);
    EXPECT(word_of(GL_ATOMIC_COUNTER_BUFFER, count, 0) >= 3);
    NO_ERROR();
}

int main(int argc, char **argv) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glTextureView = (glTextureView_proc)eglGetProcAddress("glTextureView");
    EXPECT(glTextureView);
    glClearBufferData = (glClearBufferData_proc)eglGetProcAddress("glClearBufferData");
    EXPECT(glClearBufferData);
    glClearBufferSubData = (glClearBufferSubData_proc)eglGetProcAddress("glClearBufferSubData");
    EXPECT(glClearBufferSubData);
    glInvalidateBufferData = (glInvalidateBufferData_proc)eglGetProcAddress("glInvalidateBufferData");
    EXPECT(glInvalidateBufferData);
    glInvalidateBufferSubData = (glInvalidateBufferSubData_proc)eglGetProcAddress("glInvalidateBufferSubData");
    EXPECT(glInvalidateBufferSubData);
    glInvalidateTexImage = (glInvalidateTexImage_proc)eglGetProcAddress("glInvalidateTexImage");
    EXPECT(glInvalidateTexImage);
    glMultiDrawArraysIndirect = (glMultiDrawArraysIndirect_proc)eglGetProcAddress("glMultiDrawArraysIndirect");
    EXPECT(glMultiDrawArraysIndirect);
    glMultiDrawElementsIndirect = (glMultiDrawElementsIndirect_proc)eglGetProcAddress("glMultiDrawElementsIndirect");
    EXPECT(glMultiDrawElementsIndirect);
    glGetInternalformati64v = (glGetInternalformati64v_proc)eglGetProcAddress("glGetInternalformati64v");
    EXPECT(glGetInternalformati64v);
    glShaderStorageBlockBinding = (glShaderStorageBlockBinding_proc)eglGetProcAddress("glShaderStorageBlockBinding");
    EXPECT(glShaderStorageBlockBinding);
    glVertexAttribLFormat = (glVertexAttribLFormat_proc)eglGetProcAddress("glVertexAttribLFormat");
    EXPECT(glVertexAttribLFormat);
    glBeginConditionalRender = (glBeginConditionalRender_proc)eglGetProcAddress("glBeginConditionalRender");
    EXPECT(glBeginConditionalRender);
    glEndConditionalRender = (glEndConditionalRender_proc)eglGetProcAddress("glEndConditionalRender");
    EXPECT(glEndConditionalRender);
    glGetTexImage = (glGetTexImage_proc)eglGetProcAddress("glGetTexImage");
    EXPECT(glGetTexImage);
    glGetQueryObjectiv = (glGetQueryObjectiv_proc)eglGetProcAddress("glGetQueryObjectiv");
    EXPECT(glGetQueryObjectiv);
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, SIZE, SIZE);
    void (*const parts[])(void) = {views, cube_views, buffer_clears, multi_draws, format_queries, storage_blocks, several_shaders, compute_defaults,
        long_formats, depth_mipmaps, shared_exponents, captured_writes};
    for (int k = 0; k < (int)(sizeof parts / sizeof parts[0]); k++) if (argc < 2 || atoi(argv[1]) == k) parts[k]();
    eglTerminate(display);
    puts("gl_core43: ok");
    return 0;
}
