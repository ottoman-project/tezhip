// GL 4.5: objects made and changed by name, clip control, textures read while attached, conditional draws
// turned round, cull distances, reads bounded by their caller's memory, finer derivatives, GLSL ES sources in a core
// context, and strips captured in GL's order of vertices.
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
PROC(void, glCreateBuffers, GLsizei, GLuint *);
PROC(void, glNamedBufferStorage, GLuint, GLsizeiptr, const void *, GLbitfield);
PROC(void, glNamedBufferSubData, GLuint, GLintptr, GLsizeiptr, const void *);
PROC(void, glGetNamedBufferSubData, GLuint, GLintptr, GLsizeiptr, void *);
PROC(void, glCopyNamedBufferSubData, GLuint, GLuint, GLintptr, GLintptr, GLsizeiptr);
PROC(void, glClearNamedBufferData, GLuint, GLenum, GLenum, GLenum, const void *);
PROC(void, glCreateTextures, GLenum, GLsizei, GLuint *);
PROC(void, glTextureStorage2D, GLuint, GLsizei, GLenum, GLsizei, GLsizei);
PROC(void, glTextureStorage3D, GLuint, GLsizei, GLenum, GLsizei, GLsizei, GLsizei);
PROC(void, glTextureSubImage2D, GLuint, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
PROC(void, glTextureSubImage3D, GLuint, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *);
PROC(void, glTextureParameteri, GLuint, GLenum, GLint);
PROC(void, glBindTextureUnit, GLuint, GLuint);
PROC(void, glGenerateTextureMipmap, GLuint);
PROC(void, glGetTextureImage, GLuint, GLint, GLenum, GLenum, GLsizei, void *);
PROC(void, glGetTextureSubImage, GLuint, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, GLsizei, void *);
PROC(void, glCreateFramebuffers, GLsizei, GLuint *);
PROC(void, glNamedFramebufferTexture, GLuint, GLenum, GLuint, GLint);
PROC(GLenum, glCheckNamedFramebufferStatus, GLuint, GLenum);
PROC(void, glClearNamedFramebufferfv, GLuint, GLenum, GLint, const GLfloat *);
PROC(void, glClearNamedFramebufferuiv, GLuint, GLenum, GLint, const GLuint *);
PROC(void, glNamedFramebufferDrawBuffers, GLuint, GLsizei, const GLenum *);
PROC(void, glBlitNamedFramebuffer, GLuint, GLuint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
PROC(void, glCreateVertexArrays, GLsizei, GLuint *);
PROC(void, glVertexArrayVertexBuffer, GLuint, GLuint, GLuint, GLintptr, GLsizei);
PROC(void, glVertexArrayAttribFormat, GLuint, GLuint, GLint, GLenum, GLboolean, GLuint);
PROC(void, glVertexArrayAttribBinding, GLuint, GLuint, GLuint);
PROC(void, glEnableVertexArrayAttrib, GLuint, GLuint);
PROC(void, glVertexArrayElementBuffer, GLuint, GLuint);
PROC(void, glCreateQueries, GLenum, GLsizei, GLuint *);
PROC(void, glBeginConditionalRender, GLuint, GLenum);
PROC(void, glEndConditionalRender, void);
PROC(void, glClipControl, GLenum, GLenum);
PROC(void, glTextureBarrier, void);
PROC(void, glPrimitiveRestartIndex, GLuint);
#define GL_DYNAMIC_STORAGE_BIT 0x100
#define GL_LOWER_LEFT 0x8CA1
#define GL_UPPER_LEFT 0x8CA2
#define GL_NEGATIVE_ONE_TO_ONE 0x935E
#define GL_ZERO_TO_ONE 0x935F
#define GL_CLIP_ORIGIN 0x935C
#define GL_CLIP_DEPTH_MODE 0x935D
#define GL_SAMPLES_PASSED 0x8914
#define GL_QUERY_WAIT 0x8E13
#define GL_QUERY_WAIT_INVERTED 0x8E17
#define GL_QUERY_TARGET 0x82EA
#define GL_TEXTURE_TARGET 0x1006
#define GL_CLIP_DISTANCE0 0x3000
#define GL_MAX_CULL_DISTANCES 0x82F9
#define GL_MAX_COMBINED_CLIP_AND_CULL_DISTANCES 0x82FA
#define GL_PRIMITIVE_RESTART 0x8F9D
#define GL_RGBA16_SNORM 0x8F9B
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

static const char *whole = "#version 450 core\n"
    "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }";

static GLint integer_of(GLenum name) {
    GLint value = -1;
    glGetIntegerv(name, &value);
    NO_ERROR();
    return value;
}

// Buffers by name: none of these binds anything.
static void named_buffers(void) {
    GLuint buffers[2], unmade;
    const uint32_t words[4] = {1, 2, 3, 4}, nine = 9;
    uint32_t back[4] = {0};
    glCreateBuffers(2, buffers);
    glNamedBufferStorage(buffers[0], 16, words, GL_DYNAMIC_STORAGE_BIT);
    glNamedBufferStorage(buffers[1], 16, NULL, GL_DYNAMIC_STORAGE_BIT);
    glClearNamedBufferData(buffers[1], GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, &nine);
    glNamedBufferSubData(buffers[0], 4, 4, &nine);
    glCopyNamedBufferSubData(buffers[0], buffers[1], 0, 8, 8);
    glGetNamedBufferSubData(buffers[1], 0, 16, back);
    NO_ERROR();
    EXPECT(back[0] == 9 && back[1] == 9 && back[2] == 1 && back[3] == 9);
    EXPECT(integer_of(GL_ARRAY_BUFFER_BINDING) == 0 && integer_of(GL_COPY_WRITE_BUFFER_BINDING) == 0);
    // A name glGenBuffers gave is no object yet; a format no table has is GL_INVALID_VALUE.
    glGenBuffers(1, &unmade);
    glNamedBufferSubData(unmade, 0, 4, words);
    ERROR_IS(GL_INVALID_OPERATION);
    glClearNamedBufferData(buffers[1], GL_R32UI, GL_ARRAY_BUFFER, GL_UNSIGNED_INT, &nine);
    ERROR_IS(GL_INVALID_VALUE);
    // The last buffer named is remembered: deleted, its name is no object.
    // While a range is mapped the bytes beside it may be written, and the mapping stays where it is.
    GLuint mapped;
    glGenBuffers(1, &mapped);
    glBindBuffer(GL_ARRAY_BUFFER, mapped);
    glBufferData(GL_ARRAY_BUFFER, 16, words, GL_DYNAMIC_DRAW);
    const uint32_t *held = glMapBufferRange(GL_ARRAY_BUFFER, 4, 8, GL_MAP_READ_BIT);
    EXPECT(held);
    glBufferSubData(GL_ARRAY_BUFFER, 12, 4, &nine);
    NO_ERROR();
    glBufferSubData(GL_ARRAY_BUFFER, 8, 8, words);
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(held[0] == 2 && held[1] == 3 && held[2] == 9);
    glUnmapBuffer(GL_ARRAY_BUFFER);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDeleteBuffers(2, buffers);
    glNamedBufferSubData(buffers[1], 0, 4, words);
    ERROR_IS(GL_INVALID_OPERATION);
}

// Textures by name: a cube map's faces are layers, its reads bounded.
static void named_textures(void) {
    GLuint texture, cube, sampler_unit;
    uint8_t texels[4 * 4 * 4], back[6 * 4];
    GLint value = 0;
    for (int k = 0; k < 64; k++) texels[k] = (uint8_t)(k * 3);
    glCreateTextures(GL_TEXTURE_2D, 1, &texture);
    glTextureStorage2D(texture, 3, GL_RGBA8, 4, 4);
    glTextureSubImage2D(texture, 0, 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glTextureParameteri(texture, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glGetTextureSubImage(texture, 0, 1, 2, 0, 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, 8, back);
    NO_ERROR();
    EXPECT(memcmp(back, texels + 4 * (2 * 4 + 1), 8) == 0);
    glGetTextureSubImage(texture, 0, 1, 2, 0, 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, 7, back);
    ERROR_IS(GL_INVALID_OPERATION);
    glGetTextureImage(texture, 0, GL_RGBA, GL_UNSIGNED_BYTE, 63, back);
    ERROR_IS(GL_INVALID_OPERATION);
    glGenerateTextureMipmap(texture);
    glGetTextureImage(texture, 2, GL_RGBA, GL_UNSIGNED_BYTE, 4, back);
    NO_ERROR();
    EXPECT(back[0] > 60 && back[0] < 120);
    glCreateTextures(GL_TEXTURE_CUBE_MAP, 1, &cube);
    glTextureStorage2D(cube, 1, GL_RGBA8, 1, 1);
    glTextureSubImage3D(cube, 0, 0, 0, 0, 1, 1, 6, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glGetTextureSubImage(cube, 0, 0, 0, 3, 1, 1, 2, GL_RGBA, GL_UNSIGNED_BYTE, 8, back);
    NO_ERROR();
    EXPECT(memcmp(back, texels + 12, 8) == 0);
    glBindTextureUnit(5, cube);
    glActiveTexture(GL_TEXTURE5);
    EXPECT((GLuint)integer_of(GL_TEXTURE_BINDING_CUBE_MAP) == cube && integer_of(GL_TEXTURE_BINDING_2D) == 0);
    glGetTexParameteriv(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_TARGET, &value);
    NO_ERROR();
    EXPECT(value == GL_TEXTURE_CUBE_MAP);
    glActiveTexture(GL_TEXTURE0);
    glGenTextures(1, &sampler_unit);
    glBindTextureUnit(5, sampler_unit);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindTextureUnit(5, 0);
    NO_ERROR();
}

// A framebuffer, a vertex array and their contents by name, drawn from.
static void named_scene(void) {
    GLuint texture, target, array, buffers[2];
    const float corners[8] = {-1, -1, 3, -1, -1, 3, 0, 0}, blue[4] = {0, 0, 1, 1};
    const uint16_t order[3] = {0, 1, 2};
    glCreateTextures(GL_TEXTURE_2D, 1, &texture);
    glTextureStorage2D(texture, 1, GL_RGBA8, SIZE, SIZE);
    glCreateFramebuffers(1, &target);
    glNamedFramebufferTexture(target, GL_COLOR_ATTACHMENT0, texture, 0);
    EXPECT(glCheckNamedFramebufferStatus(target, GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearNamedFramebufferfv(target, GL_COLOR, 0, blue);
    const GLenum several = GL_FRONT_AND_BACK;
    glNamedFramebufferDrawBuffers(target, 1, &several);
    ERROR_IS(GL_INVALID_ENUM);
    glCreateBuffers(2, buffers);
    glNamedBufferStorage(buffers[0], sizeof corners, corners, 0);
    glNamedBufferStorage(buffers[1], sizeof order, order, 0);
    glCreateVertexArrays(1, &array);
    glVertexArrayVertexBuffer(array, 3, buffers[0], 0, 8);
    glVertexArrayAttribFormat(array, 1, 2, GL_FLOAT, GL_FALSE, 0);
    glVertexArrayAttribBinding(array, 1, 3);
    glEnableVertexArrayAttrib(array, 1);
    glVertexArrayElementBuffer(array, buffers[1]);
    GLuint program = program_of("#version 450 core\nlayout(location = 1) in vec2 at;\nvoid main() { gl_Position = vec4(at, 0, 1); }", NULL, NULL, NULL,
        "#version 450 core\nout vec4 o;\nvoid main() { o = gl_FragCoord.x < 8.0 ? vec4(1, 0, 0, 1) : vec4(0, 1, 0, 1); }", NULL);
    GLint before = integer_of(GL_VERTEX_ARRAY_BINDING);
    glUseProgram(program);
    glBindVertexArray(array);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, SIZE, 16);
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, NULL);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitNamedFramebuffer(target, 0, 0, 0, SIZE, SIZE, 0, 0, SIZE, SIZE, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    pixel_is(2, 2, 255, 0, 0, __LINE__);
    pixel_is(20, 2, 0, 255, 0, __LINE__);
    pixel_is(20, 20, 0, 0, 255, __LINE__);
    glBindVertexArray((GLuint)before);
}

// glClipControl: rows from the top, and depths from 0 to 1 kept as they are.
static void clip_controls(void) {
    GLuint program = program_of("#version 450 core\nuniform float depth;\n"
        "void main() { gl_Position = vec4(gl_VertexID & 1, gl_VertexID >> 1, depth, 1); }", NULL, NULL, NULL,
        "#version 450 core\nout vec4 o;\nvoid main() { o = vec4(1, gl_FragCoord.z, gl_FrontFacing, 1); }", NULL);
    GLint depth = glGetUniformLocation(program, "depth");
    EXPECT(integer_of(GL_CLIP_ORIGIN) == GL_LOWER_LEFT && integer_of(GL_CLIP_DEPTH_MODE) == GL_NEGATIVE_ONE_TO_ONE);
    glUseProgram(program);
    for (int k = 0; k < 4; k++) {
        const int upper = k & 1, zero = k >> 1;
        glClipControl(upper ? GL_UPPER_LEFT : GL_LOWER_LEFT, zero ? GL_ZERO_TO_ONE : GL_NEGATIVE_ONE_TO_ONE);
        glClear(GL_COLOR_BUFFER_BIT);
        glUniform1f(depth, 0.5f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        NO_ERROR();
        // The triangle covers the corner from the middle right and up, or down: its front stays its front (14.6.1).
        pixel_is(17, upper ? 14 : 17, 255, zero ? 128 : 191, 255, __LINE__);
        pixel_is(17, upper ? 17 : 14, 0, 0, 0, __LINE__);
        glClear(GL_COLOR_BUFFER_BIT);
        glUniform1f(depth, -0.5f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        pixel_is(17, upper ? 14 : 17, zero ? 0 : 255, zero ? 0 : 64, zero ? 0 : 255, __LINE__);
    }
    glClipControl(GL_LOWER_LEFT, GL_BACK);
    ERROR_IS(GL_INVALID_ENUM);
    glClipControl(GL_LOWER_LEFT, GL_NEGATIVE_ONE_TO_ONE);
}

// A texture read while it is attached: half of it written from the other half, then each texel from itself after barriers.
// (Host Vulkan keeps attachments in a layout nothing samples: a recorded deviation.)
static void barriers(void) {
    if (!metal) return;
    GLuint texture, target;
    static uint32_t texels[SIZE * SIZE];
    for (int k = 0; k < SIZE * SIZE; k++) texels[k] = (uint32_t)k;
    glCreateTextures(GL_TEXTURE_2D, 1, &texture);
    glTextureStorage2D(texture, 1, GL_R32UI, SIZE, SIZE);
    glTextureSubImage2D(texture, 0, 0, 0, SIZE, SIZE, GL_RED_INTEGER, GL_UNSIGNED_INT, texels);
    glTextureParameteri(texture, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTextureParameteri(texture, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glCreateFramebuffers(1, &target);
    glNamedFramebufferTexture(target, GL_COLOR_ATTACHMENT0, texture, 0);
    GLuint program = program_of(whole, NULL, NULL, NULL, "#version 450 core\nlayout(binding = 0) uniform usampler2D from;\nuniform ivec2 by;\nout uint o;\n"
        "void main() { o = texelFetch(from, ivec2(gl_FragCoord.xy) + by, 0).x + 1000u; }", NULL);
    GLint by = glGetUniformLocation(program, "by");
    glUseProgram(program);
    glBindTextureUnit(0, texture);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glEnable(GL_SCISSOR_TEST);
    glScissor(SIZE / 2, 0, SIZE / 2, SIZE);
    glUniform2i(by, -SIZE / 2, 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glScissor(0, 0, SIZE, SIZE);
    glUniform2i(by, 0, 0);
    for (int k = 0; k < 3; k++) {
        glTextureBarrier();
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glDisable(GL_SCISSOR_TEST);
    static uint32_t back[SIZE * SIZE];
    glGetTextureImage(texture, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, sizeof back, back);
    NO_ERROR();
    for (int k = 0; k < SIZE * SIZE; k++) {
        const int right = k % SIZE >= SIZE / 2;
        const uint32_t wanted = (uint32_t)(right ? k - SIZE / 2 + 1000 : k) + 3000;
        if (back[k] != wanted) { fprintf(stderr, "texel %d is %u, expected %u\n", k, back[k], wanted); exit(1); }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTextureUnit(0, 0);
}

// Draws that go ahead when a query counted nothing.
static void inverted(void) {
    GLuint queries[2];
    GLint kind = 0;
    glCreateQueries(GL_SAMPLES_PASSED, 2, queries);
    glGetQueryObjectuiv(queries[0], GL_QUERY_TARGET, (GLuint *)&kind);
    NO_ERROR();
    EXPECT(kind == GL_SAMPLES_PASSED);
    GLuint program = program_of(whole, NULL, NULL, NULL, "#version 450 core\nout vec4 o;\nvoid main() { o = vec4(1, 0, 0, 1); }", NULL);
    glUseProgram(program);
    for (int k = 0; k < 2; k++) {
        glBeginQuery(GL_SAMPLES_PASSED, queries[k]);
        if (k) glDrawArrays(GL_TRIANGLES, 0, 3);
        glEndQuery(GL_SAMPLES_PASSED);
        for (int m = 0; m < 2; m++) {
            glClear(GL_COLOR_BUFFER_BIT);
            glBeginConditionalRender(queries[k], m ? GL_QUERY_WAIT_INVERTED : GL_QUERY_WAIT);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glEndConditionalRender();
            NO_ERROR();
            pixel_is(9, 9, k != m ? 255 : 0, 0, 0, __LINE__);
        }
    }
}

// A primitive goes when one cull distance is negative at all its vertices, not when they are negative at different ones;
// clip distances beside them clip as before.
static void culls(void) {
    EXPECT(integer_of(GL_MAX_CULL_DISTANCES) == 8 && integer_of(GL_MAX_COMBINED_CLIP_AND_CULL_DISTANCES) == 8);
    GLuint program = program_of("#version 450 core\nuniform int way;\nout gl_PerVertex { vec4 gl_Position; float gl_ClipDistance[1]; float gl_CullDistance[2]; };\n"
        "void main() {\n"
        "    gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1);\n"
        "    gl_ClipDistance[0] = gl_Position.x;\n"
        "    gl_CullDistance[0] = way == 1 ? -1.0 : way == 2 && gl_VertexID != 1 ? -1.0 : 1.0;\n"
        "    gl_CullDistance[1] = way == 2 && gl_VertexID == 1 ? -1.0 : 0.0;\n"
        "}", NULL, NULL, NULL, "#version 450 core\nout vec4 o;\nvoid main() { o = vec4(1, 0, 0, 1); }", NULL);
    glUseProgram(program);
    glEnable(GL_CLIP_DISTANCE0);
    for (int way = 0; way < 3; way++) {
        glUniform1i(glGetUniformLocation(program, "way"), way);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        NO_ERROR();
        pixel_is(24, 9, way == 1 ? 0 : 255, 0, 0, __LINE__);
        pixel_is(4, 9, 0, 0, 0, __LINE__);
    }
    glDisable(GL_CLIP_DISTANCE0);
}

// GLSL 4.50's derivatives, mixes of integers and sizes of samples, and a program of ES 3.10's GLSL beside it.
static void shading(void) {
    GLuint program = program_of(whole, NULL, NULL, NULL, "#version 450 core\nlayout(binding = 0) uniform sampler2DMS many;\nout vec4 o;\n"
        "void main() {\n"
        "    float v = floor(gl_FragCoord.x) * floor(gl_FragCoord.x);\n"
        "    int row = int(gl_FragCoord.x);\n"
        "    bool fine = dFdxFine(v) == float((row | 1) * (row | 1) - (row & ~1) * (row & ~1));\n"
        "    bool coarse = abs(fwidthCoarse(v)) > 0.0 || row < 0;\n"
        "    o = vec4(mix(0, 1, fine), mix(0u, 1u, coarse), textureSamples(many) == 4 ? 1 : 0, 1);\n"
        "}", NULL);
    GLuint many;
    glGenTextures(1, &many);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, many);
    PROC(void, glTexImage2DMultisample, GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean);
    glTexImage2DMultisample = (glTexImage2DMultisample_proc)eglGetProcAddress("glTexImage2DMultisample");
    glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, 4, 4, GL_TRUE);
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    NO_ERROR();
    pixel_is(10, 10, 255, 255, 255, __LINE__);
    pixel_is(13, 10, 255, 255, 255, __LINE__);
    GLuint embedded = program_of("#version 310 es\nvoid main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }", NULL, NULL,
        NULL, "#version 310 es\nprecision highp float;\nout vec4 o;\nvoid main() { o = vec4(0, 1, 0, 1); }", NULL);
    glUseProgram(embedded);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(10, 10, 0, 255, 0, __LINE__);
    // One separable stage of it, its other the pipeline's.
    const char *text = "#version 310 es\nprecision highp float;\nout vec4 o;\nvoid main() { o = vec4(0, 0, 1, 1); }";
    const char *vertex_text = "#version 310 es\nvoid main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }";
    GLuint pipeline, stages[2] = {glCreateShaderProgramv(GL_VERTEX_SHADER, 1, &vertex_text), glCreateShaderProgramv(GL_FRAGMENT_SHADER, 1, &text)};
    glGenProgramPipelines(1, &pipeline);
    glUseProgramStages(pipeline, GL_VERTEX_SHADER_BIT, stages[0]);
    glUseProgramStages(pipeline, GL_FRAGMENT_SHADER_BIT, stages[1]);
    glUseProgram(0);
    glBindProgramPipeline(pipeline);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    NO_ERROR();
    pixel_is(10, 10, 0, 0, 255, __LINE__);
    glBindProgramPipeline(0);
}

// A strip's odd triangles are captured with their first two vertices swapped, a restarting strip's by their place in its
// run; a fan's from its first vertex (table 10.1).
static void captured_order(void) {
    if (!metal) return;
    static const char *numbered = "#version 450 core\nflat out int number;\nvoid main() { number = gl_VertexID; gl_Position = vec4(0, 0, 0, 1); }";
    static const uint16_t order[8] = {0, 1, 2, 3, 0xffff, 4, 5, 6};
    static const int wanted[3][9] = {{0, 1, 2, 2, 1, 3, 2, 3, 4}, {0, 1, 2, 2, 1, 3, 4, 5, 6}, {0, 1, 2, 0, 2, 3, 0, 3, 4}};
    glUseProgram(program_of(numbered, NULL, NULL, NULL, "#version 450 core\nflat in int number;\nout vec4 o;\nvoid main() { o = vec4(number); }", "number"));
    GLuint captured, indices;
    int32_t words[9];
    glCreateBuffers(1, &indices);
    glNamedBufferStorage(indices, sizeof order, order, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    glPrimitiveRestartIndex(0xffff);
    for (int k = 0; k < 3; k++) {
        glCreateBuffers(1, &captured);
        glNamedBufferStorage(captured, sizeof words, NULL, 0);
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, captured);
        glBeginTransformFeedback(GL_TRIANGLES);
        if (k == 1) {
            glEnable(GL_PRIMITIVE_RESTART);
            glDrawElements(GL_TRIANGLE_STRIP, 8, GL_UNSIGNED_SHORT, NULL);
            glDisable(GL_PRIMITIVE_RESTART);
        } else glDrawArrays(k ? GL_TRIANGLE_FAN : GL_TRIANGLE_STRIP, 0, 5);
        glEndTransformFeedback();
        glGetNamedBufferSubData(captured, 0, sizeof words, words);
        NO_ERROR();
        for (int m = 0; m < 9; m++)
            if (words[m] != wanted[k][m]) { fprintf(stderr, "capture %d: vertex %d is %d, expected %d\n", k, m, words[m], wanted[k][m]); exit(1); }
    }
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
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glGetTexImage = (glGetTexImage_proc)eglGetProcAddress("glGetTexImage");
    EXPECT(glGetTexImage);
    glCreateBuffers = (glCreateBuffers_proc)eglGetProcAddress("glCreateBuffers");
    EXPECT(glCreateBuffers);
    glNamedBufferStorage = (glNamedBufferStorage_proc)eglGetProcAddress("glNamedBufferStorage");
    EXPECT(glNamedBufferStorage);
    glNamedBufferSubData = (glNamedBufferSubData_proc)eglGetProcAddress("glNamedBufferSubData");
    EXPECT(glNamedBufferSubData);
    glGetNamedBufferSubData = (glGetNamedBufferSubData_proc)eglGetProcAddress("glGetNamedBufferSubData");
    EXPECT(glGetNamedBufferSubData);
    glCopyNamedBufferSubData = (glCopyNamedBufferSubData_proc)eglGetProcAddress("glCopyNamedBufferSubData");
    EXPECT(glCopyNamedBufferSubData);
    glClearNamedBufferData = (glClearNamedBufferData_proc)eglGetProcAddress("glClearNamedBufferData");
    EXPECT(glClearNamedBufferData);
    glCreateTextures = (glCreateTextures_proc)eglGetProcAddress("glCreateTextures");
    EXPECT(glCreateTextures);
    glTextureStorage2D = (glTextureStorage2D_proc)eglGetProcAddress("glTextureStorage2D");
    EXPECT(glTextureStorage2D);
    glTextureStorage3D = (glTextureStorage3D_proc)eglGetProcAddress("glTextureStorage3D");
    EXPECT(glTextureStorage3D);
    glTextureSubImage2D = (glTextureSubImage2D_proc)eglGetProcAddress("glTextureSubImage2D");
    EXPECT(glTextureSubImage2D);
    glTextureSubImage3D = (glTextureSubImage3D_proc)eglGetProcAddress("glTextureSubImage3D");
    EXPECT(glTextureSubImage3D);
    glTextureParameteri = (glTextureParameteri_proc)eglGetProcAddress("glTextureParameteri");
    EXPECT(glTextureParameteri);
    glBindTextureUnit = (glBindTextureUnit_proc)eglGetProcAddress("glBindTextureUnit");
    EXPECT(glBindTextureUnit);
    glGenerateTextureMipmap = (glGenerateTextureMipmap_proc)eglGetProcAddress("glGenerateTextureMipmap");
    EXPECT(glGenerateTextureMipmap);
    glGetTextureImage = (glGetTextureImage_proc)eglGetProcAddress("glGetTextureImage");
    EXPECT(glGetTextureImage);
    glGetTextureSubImage = (glGetTextureSubImage_proc)eglGetProcAddress("glGetTextureSubImage");
    EXPECT(glGetTextureSubImage);
    glCreateFramebuffers = (glCreateFramebuffers_proc)eglGetProcAddress("glCreateFramebuffers");
    EXPECT(glCreateFramebuffers);
    glNamedFramebufferTexture = (glNamedFramebufferTexture_proc)eglGetProcAddress("glNamedFramebufferTexture");
    EXPECT(glNamedFramebufferTexture);
    glCheckNamedFramebufferStatus = (glCheckNamedFramebufferStatus_proc)eglGetProcAddress("glCheckNamedFramebufferStatus");
    EXPECT(glCheckNamedFramebufferStatus);
    glClearNamedFramebufferfv = (glClearNamedFramebufferfv_proc)eglGetProcAddress("glClearNamedFramebufferfv");
    EXPECT(glClearNamedFramebufferfv);
    glClearNamedFramebufferuiv = (glClearNamedFramebufferuiv_proc)eglGetProcAddress("glClearNamedFramebufferuiv");
    EXPECT(glClearNamedFramebufferuiv);
    glNamedFramebufferDrawBuffers = (glNamedFramebufferDrawBuffers_proc)eglGetProcAddress("glNamedFramebufferDrawBuffers");
    EXPECT(glNamedFramebufferDrawBuffers);
    glBlitNamedFramebuffer = (glBlitNamedFramebuffer_proc)eglGetProcAddress("glBlitNamedFramebuffer");
    EXPECT(glBlitNamedFramebuffer);
    glCreateVertexArrays = (glCreateVertexArrays_proc)eglGetProcAddress("glCreateVertexArrays");
    EXPECT(glCreateVertexArrays);
    glVertexArrayVertexBuffer = (glVertexArrayVertexBuffer_proc)eglGetProcAddress("glVertexArrayVertexBuffer");
    EXPECT(glVertexArrayVertexBuffer);
    glVertexArrayAttribFormat = (glVertexArrayAttribFormat_proc)eglGetProcAddress("glVertexArrayAttribFormat");
    EXPECT(glVertexArrayAttribFormat);
    glVertexArrayAttribBinding = (glVertexArrayAttribBinding_proc)eglGetProcAddress("glVertexArrayAttribBinding");
    EXPECT(glVertexArrayAttribBinding);
    glEnableVertexArrayAttrib = (glEnableVertexArrayAttrib_proc)eglGetProcAddress("glEnableVertexArrayAttrib");
    EXPECT(glEnableVertexArrayAttrib);
    glVertexArrayElementBuffer = (glVertexArrayElementBuffer_proc)eglGetProcAddress("glVertexArrayElementBuffer");
    EXPECT(glVertexArrayElementBuffer);
    glCreateQueries = (glCreateQueries_proc)eglGetProcAddress("glCreateQueries");
    EXPECT(glCreateQueries);
    glBeginConditionalRender = (glBeginConditionalRender_proc)eglGetProcAddress("glBeginConditionalRender");
    EXPECT(glBeginConditionalRender);
    glEndConditionalRender = (glEndConditionalRender_proc)eglGetProcAddress("glEndConditionalRender");
    EXPECT(glEndConditionalRender);
    glClipControl = (glClipControl_proc)eglGetProcAddress("glClipControl");
    EXPECT(glClipControl);
    glTextureBarrier = (glTextureBarrier_proc)eglGetProcAddress("glTextureBarrier");
    EXPECT(glTextureBarrier);
    glPrimitiveRestartIndex = (glPrimitiveRestartIndex_proc)eglGetProcAddress("glPrimitiveRestartIndex");
    EXPECT(glPrimitiveRestartIndex);
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, SIZE, SIZE);
    void (*const parts[])(void) = {named_buffers, named_textures, named_scene, clip_controls, barriers, inverted, culls, shading, captured_order};
    for (int k = 0; k < (int)(sizeof parts / sizeof parts[0]); k++) if (argc < 2 || atoi(argv[1]) == k) parts[k]();
    eglTerminate(display);
    puts("gl_core45: ok");
    return 0;
}
