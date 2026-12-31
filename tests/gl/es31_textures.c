// Tezhip's ES 3.1 multisample textures, sample mask and stencil texturing. Multisample:
// glTexStorage2DMultisample's image drawn into through sample masks (glSampleMaski) and each sample read back by texelFetch in a
// compute shader, an integer format's too, the sample positions, level queries, format queries and errors. Stencil texturing:
// a depth-stencil texture's stencil (uploaded, and drawn) read by usampler2D and usampler2DArray with
// GL_DEPTH_STENCIL_TEXTURE_MODE GL_STENCIL_INDEX, its depth again with GL_DEPTH_COMPONENT, a linear filter's incompleteness, and
// the errors. Stencil indices alone (GL_OES_texture_stencil8). An ES 3.0 context refuses all of it.
#include <math.h>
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
#define SAME(got, wanted) do { long g_ = (long)(got), w_ = (long)(wanted); if (g_ != w_) { fprintf(stderr, "%s:%d: %s is %ld, expected %ld\n", __FILE__, __LINE__, #got, g_, w_); exit(1); } } while (0)
#define W 8
#define H 4
#define TEXTURE_2D_MULTISAMPLE_ARRAY 0x9102
#define TEXTURE_RECTANGLE 0x84F5

// ES 3.1's commands, found as an application finds them (unfinished: eglGetProcAddress gives them to harnesses alone).
#define COMMANDS(X) \
    X(PFNGLTEXSTORAGE2DMULTISAMPLEPROC, glTexStorage2DMultisample) X(PFNGLSAMPLEMASKIPROC, glSampleMaski) \
    X(PFNGLGETMULTISAMPLEFVPROC, glGetMultisamplefv) X(PFNGLGETTEXLEVELPARAMETERIVPROC, glGetTexLevelParameteriv) \
    X(PFNGLDISPATCHCOMPUTEPROC, glDispatchCompute) X(PFNGLMEMORYBARRIERPROC, glMemoryBarrier)
#define DECLARE(type, name) static type p_##name;
COMMANDS(DECLARE)

static GLuint program_of(const char *vertex, const char *other) {
    GLuint program = glCreateProgram();
    const char *texts[2] = {vertex, other};
    for (int k = 0; k < 2; k++) {
        if (!texts[k]) continue;
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : vertex ? GL_FRAGMENT_SHADER : GL_COMPUTE_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint status = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    if (!status) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    NO_ERROR();
    return program;
}

// Covers the target at depth `z`.
static const char *cover = "#version 310 es\nuniform float z;\nvoid main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0; gl_Position = vec4(p, z, 1); }\n";

static GLuint results;

static void run(GLuint program, GLuint x, GLuint y, GLuint z) {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
    glUseProgram(program);
    p_glDispatchCompute(x, y, z);
    p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    NO_ERROR();
}

static void read_results(void *out, size_t bytes) {
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    const void *mapped = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)bytes, GL_MAP_READ_BIT);
    EXPECT(mapped != NULL);
    memcpy(out, mapped, bytes);
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    NO_ERROR();
}

static GLint integer(GLenum name) { GLint v = -1; glGetIntegerv(name, &v); NO_ERROR(); return v; }
static GLint level_value(GLenum target, GLenum name) { GLint v = -1; p_glGetTexLevelParameteriv(target, 0, name, &v); NO_ERROR(); return v; }
static GLint parameter(GLenum target, GLenum name) { GLint v = -1; glGetTexParameteriv(target, name, &v); NO_ERROR(); return v; }

static GLuint multisample_texture(GLsizei samples, GLenum format) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, t);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples, format, W, H, GL_TRUE);
    NO_ERROR();
    return t;
}

static GLuint framebuffer(void) {
    GLuint f = 0;
    glGenFramebuffers(1, &f);
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    return f;
}

static void multisample(void) {
    SAME(integer(GL_MAX_SAMPLE_MASK_WORDS), 1);
    EXPECT(integer(GL_MAX_COLOR_TEXTURE_SAMPLES) >= 1 && integer(GL_MAX_DEPTH_TEXTURE_SAMPLES) >= 1 && integer(GL_MAX_INTEGER_SAMPLES) >= 1);
    EXPECT(!glIsEnabled(GL_SAMPLE_MASK));
    GLint word = 0;
    glGetIntegeri_v(GL_SAMPLE_MASK_VALUE, 0, &word);
    SAME(word, -1);
    glGetIntegeri_v(GL_SAMPLE_MASK_VALUE, 1, &word);
    ERROR_IS(GL_INVALID_VALUE);
    p_glSampleMaski(1, 0);
    ERROR_IS(GL_INVALID_VALUE);

    GLint counts[4] = {0}, count = 0;
    glGetInternalformativ(GL_TEXTURE_2D_MULTISAMPLE, GL_RGBA8, GL_NUM_SAMPLE_COUNTS, 1, &count);
    glGetInternalformativ(GL_TEXTURE_2D_MULTISAMPLE, GL_RGBA8, GL_SAMPLES, 4, counts);
    NO_ERROR();
    EXPECT(count >= 1 && counts[0] == integer(GL_MAX_COLOR_TEXTURE_SAMPLES));
    glGetInternalformativ(GL_TEXTURE_2D_MULTISAMPLE, GL_R32UI, GL_NUM_SAMPLE_COUNTS, 1, &count);
    EXPECT(count >= 1);
    glGetInternalformativ(GL_TEXTURE_2D, GL_RGBA8, GL_NUM_SAMPLE_COUNTS, 1, &count);
    ERROR_IS(GL_INVALID_ENUM);

    // Each mask bit's sample takes its own color; bit 3's stays clear.
    GLuint t = multisample_texture(4, GL_RGBA8);
    SAME(integer(GL_TEXTURE_BINDING_2D_MULTISAMPLE), t);
    SAME(level_value(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_SAMPLES), 4);
    SAME(level_value(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_FIXED_SAMPLE_LOCATIONS), 1);
    SAME(level_value(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_WIDTH), W);
    SAME(level_value(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_HEIGHT), H);
    SAME(level_value(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_INTERNAL_FORMAT), GL_RGBA8);
    SAME(parameter(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_IMMUTABLE_FORMAT), 1);
    GLuint f = framebuffer();
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, t, 0);
    NO_ERROR();
    SAME(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
    SAME(integer(GL_SAMPLES), 4);
    for (GLuint k = 0; k < 4; k++) {
        GLfloat at[2] = {-1, -1};
        p_glGetMultisamplefv(GL_SAMPLE_POSITION, k, at);
        NO_ERROR();
        EXPECT(at[0] > 0 && at[0] < 1 && at[1] > 0 && at[1] < 1);
    }
    GLfloat at[2];
    p_glGetMultisamplefv(GL_SAMPLE_POSITION, 4, at);
    ERROR_IS(GL_INVALID_VALUE);
    glViewport(0, 0, W, H);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint paint = program_of(cover, "#version 310 es\nprecision highp float;\nuniform vec4 color;\nout vec4 c;\nvoid main() { c = color; }\n");
    glUseProgram(paint);
    glEnable(GL_SAMPLE_MASK);
    EXPECT(glIsEnabled(GL_SAMPLE_MASK));
    for (int k = 0; k < 3; k++) {
        p_glSampleMaski(0, 1u << k);
        glGetIntegeri_v(GL_SAMPLE_MASK_VALUE, 0, &word);
        SAME(word, 1 << k);
        glUniform4f(glGetUniformLocation(paint, "color"), k == 0, k == 1, k == 2, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glDisable(GL_SAMPLE_MASK);
    NO_ERROR();
    GLuint fetch = program_of(NULL, "#version 310 es\nlayout(local_size_x = 1) in;\nuniform highp sampler2DMS s;\n"
        "layout(std430, binding = 0) buffer B { vec4 texels[]; };\n"
        "void main() { ivec3 g = ivec3(gl_GlobalInvocationID); ivec2 n = textureSize(s); texels[(g.y * n.x + g.x) * 4 + g.z] = texelFetch(s, g.xy, g.z); }\n");
    run(fetch, W, H, 4);
    float texels[W * H * 4][4];
    read_results(texels, sizeof texels);
    for (int k = 0; k < W * H * 4; k++)
        for (int n = 0; n < 4; n++) {
            float wanted = n == 3 ? 1.0f : k % 4 == n ? 1.0f : 0.0f;
            if (texels[k][n] != wanted) { fprintf(stderr, "sample %d component %d is %f, expected %f\n", k, n, texels[k][n], wanted); exit(1); }
        }

    // An integer format, which ES 3.1 multisamples too.
    GLuint u = multisample_texture(4, GL_R32UI);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, u, 0);
    SAME(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
    const GLuint seven[4] = {7, 0, 0, 0};
    glClearBufferuiv(GL_COLOR, 0, seven);
    GLuint number = program_of(cover, "#version 310 es\nprecision highp float;\nout highp uint c;\nvoid main() { c = 4000000000u; }\n");
    glUseProgram(number);
    glEnable(GL_SAMPLE_MASK);
    p_glSampleMaski(0, 0xa);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_SAMPLE_MASK);
    p_glSampleMaski(0, ~0u);
    GLuint fetch_u = program_of(NULL, "#version 310 es\nlayout(local_size_x = 1) in;\nuniform highp usampler2DMS s;\n"
        "layout(std430, binding = 0) buffer B { uint texels[]; };\n"
        "void main() { ivec3 g = ivec3(gl_GlobalInvocationID); texels[(g.y * 8 + g.x) * 4 + g.z] = texelFetch(s, g.xy, g.z).x; }\n");
    run(fetch_u, W, H, 4);
    uint32_t numbers[W * H * 4];
    read_results(numbers, sizeof numbers);
    for (int k = 0; k < W * H * 4; k++) SAME(numbers[k], (k & 1) ? 4000000000u : 7u);

    // Its state: swizzles and levels, no sampler state; a base level of 0 alone.
    glTexParameteri(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_SWIZZLE_R, GL_RED);
    glTexParameteri(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_MAX_LEVEL, 1000);
    NO_ERROR();
    glTexParameteri(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_BASE_LEVEL, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    glTexParameteri(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    ERROR_IS(GL_INVALID_ENUM);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_OPERATION);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D, 4, GL_RGBA8, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_ENUM);
    // GL_OES_texture_storage_multisample_2d_array's target, and one ES does not have.
    glBindTexture(TEXTURE_2D_MULTISAMPLE_ARRAY, 0);
    NO_ERROR();
    glBindTexture(TEXTURE_RECTANGLE, 0);
    ERROR_IS(GL_INVALID_ENUM);
    GLuint v = 0;
    glGenTextures(1, &v);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, v);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 0, GL_RGBA8, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_VALUE);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, 0, H, GL_TRUE);
    ERROR_IS(GL_INVALID_VALUE);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, counts[0] + 1, GL_RGBA8, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_OPERATION);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGB9_E5, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_ENUM);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_ENUM);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_RGBA8, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &f);
    glDeleteTextures(1, &t);
    glDeleteTextures(1, &u);
    glDeleteTextures(1, &v);
    glDeleteProgram(paint); glDeleteProgram(number); glDeleteProgram(fetch); glDeleteProgram(fetch_u);
    NO_ERROR();
}

static void nearest(GLenum target) {
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

static const char *stencil_2d = "#version 310 es\nlayout(local_size_x = 1) in;\nuniform highp usampler2D s;\nlayout(std430, binding = 0) buffer B { uvec4 texels[]; };\n"
    "void main() { ivec2 g = ivec2(gl_GlobalInvocationID); texels[g.y * 8 + g.x] = texture(s, (vec2(g) + 0.5) / vec2(8, 4)); }\n";
static const char *depth_2d = "#version 310 es\nlayout(local_size_x = 1) in;\nuniform highp sampler2D s;\nlayout(std430, binding = 0) buffer B { vec4 texels[]; };\n"
    "void main() { ivec2 g = ivec2(gl_GlobalInvocationID); texels[g.y * 8 + g.x] = texture(s, (vec2(g) + 0.5) / vec2(8, 4)); }\n";
static const char *stencil_array = "#version 310 es\nlayout(local_size_x = 1) in;\nuniform highp usampler2DArray s;\nlayout(std430, binding = 0) buffer B { uvec4 texels[]; };\n"
    "void main() { ivec3 g = ivec3(gl_GlobalInvocationID); texels[(g.z * 4 + g.y) * 8 + g.x] = texelFetch(s, g, 0); }\n";

static void stencil_texturing(void) {
    GLuint read_stencil = program_of(NULL, stencil_2d), read_depth = program_of(NULL, depth_2d), read_array = program_of(NULL, stencil_array);
    GLuint t = 0, a = 0;
    uint32_t texels[W * H * 2], got[W * H * 2][4];
    float depths[W * H][4];
    for (int k = 0; k < W * H * 2; k++) texels[k] = ((uint32_t)(k % 2 ? 0xc00000 : 0x400000) << 8) | (uint32_t)(k * 3 + 5);
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH24_STENCIL8, W, H);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, texels);
    nearest(GL_TEXTURE_2D);
    SAME(parameter(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE), GL_DEPTH_COMPONENT);
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX);
    NO_ERROR();
    SAME(parameter(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE), GL_STENCIL_INDEX);
    run(read_stencil, W, H, 1);
    read_results(got, sizeof(got) / 2);
    for (int k = 0; k < W * H; k++) { SAME(got[k][0], k * 3 + 5); SAME(got[k][1], 0); SAME(got[k][2], 0); SAME(got[k][3], 1); }
    // The depth again, then the stencil: both views stay the texture's.
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_DEPTH_COMPONENT);
    run(read_depth, W, H, 1);
    read_results(depths, sizeof depths);
    for (int k = 0; k < W * H; k++) EXPECT(fabsf(depths[k][0] - (k % 2 ? 0.75f : 0.25f)) < 1e-4f);
    // Integers filter by nearest alone: a linear filter leaves the texture incomplete, which reads 0, 0, 0, 1.
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    run(read_stencil, W, H, 1);
    read_results(got, sizeof(got) / 2);
    for (int k = 0; k < W * H; k++) { SAME(got[k][0], 0); SAME(got[k][3], 1); }
    nearest(GL_TEXTURE_2D);

    // Stencil a draw writes, over the left half.
    GLuint f = framebuffer(), color = 0;
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, t, 0);
    SAME(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
    glClearStencil(9);
    glClear(GL_STENCIL_BUFFER_BIT);
    GLuint paint = program_of(cover, "#version 310 es\nprecision highp float;\nout vec4 c;\nvoid main() { c = vec4(1); }\n");
    glUseProgram(paint);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 200, 0xff);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, W / 2, H);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    run(read_stencil, W, H, 1);
    read_results(got, sizeof(got) / 2);
    for (int k = 0; k < W * H; k++) SAME(got[k][0], k % W < W / 2 ? 200 : 9);

    // An array's layers, of the 32-bit float format.
    struct { float depth; uint32_t stencil; } wide[W * H * 2];
    for (int k = 0; k < W * H * 2; k++) { wide[k].depth = 0.5f; wide[k].stencil = (uint32_t)(255 - k); }
    glGenTextures(1, &a);
    glBindTexture(GL_TEXTURE_2D_ARRAY, a);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH32F_STENCIL8, W, H, 2);
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, W, H, 2, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, wide);
    nearest(GL_TEXTURE_2D_ARRAY);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX);
    run(read_array, W, H, 2);
    read_results(got, sizeof got);
    for (int k = 0; k < W * H * 2; k++) SAME(got[k][0], 255 - k);

    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_RED);
    ERROR_IS(GL_INVALID_ENUM);
    glDeleteTextures(1, &t);
    glDeleteTextures(1, &a);
    glDeleteFramebuffers(1, &f);
    glDeleteRenderbuffers(1, &color);
    NO_ERROR();
}

static const char *stencil_level = "#version 310 es\nlayout(local_size_x = 1) in;\nuniform highp usampler2D s;\nuniform int level;\n"
    "layout(std430, binding = 0) buffer B { uvec4 texels[]; };\n"
    "void main() { ivec2 g = ivec2(gl_GlobalInvocationID); texels[g.y * int(gl_NumWorkGroups.x) + g.x] = texelFetch(s, g, level); }\n";

static void stencils_are(GLuint program, int level, int width, int height, const uint8_t *wanted) {
    uint32_t got[W * H * 2][4];
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "level"), level);
    run(program, width, height, 1);
    read_results(got, sizeof(uint32_t[4]) * (size_t)(width * height));
    for (int k = 0; k < width * height; k++) { SAME(got[k][0], wanted[k]); SAME(got[k][1], 0); SAME(got[k][2], 0); SAME(got[k][3], 1); }
}

// GL_OES_texture_stencil8: textures of stencil indices alone, uploaded, updated, made again for more levels, copied, drawn
// into and read, single- and multisampled.
static void stencil_indices(void) {
    PFNGLCOPYIMAGESUBDATAEXTPROC copy = (PFNGLCOPYIMAGESUBDATAEXTPROC)eglGetProcAddress("glCopyImageSubDataEXT");
    GLuint read_level = program_of(NULL, stencil_level), read_array = program_of(NULL, stencil_array), t[4];
    uint8_t texels[W * H * 2], small[W * H];
    EXPECT(copy && strstr((const char *)glGetString(GL_EXTENSIONS), "GL_OES_texture_stencil8"));
    for (int k = 0; k < W * H * 2; k++) texels[k] = (uint8_t)(k * 37 + 11);
    for (int k = 0; k < W * H; k++) small[k] = (uint8_t)(200 - k * 5);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glGenTextures(4, t);

    // A mutable texture 6 by 4 (rows no multiple of 4 bytes): its first level read, then a second, which makes the image again.
    glBindTexture(GL_TEXTURE_2D, t[0]);
    nearest(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_STENCIL_INDEX8, 6, 4, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, texels);
    NO_ERROR();
    stencils_are(read_level, 0, 6, 4, texels);
    glTexImage2D(GL_TEXTURE_2D, 1, GL_STENCIL_INDEX8, 3, 2, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, small);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1);
    stencils_are(read_level, 0, 6, 4, texels);
    stencils_are(read_level, 1, 3, 2, small);
    // A box within it.
    glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 1, 3, 2, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, small);
    NO_ERROR();
    uint8_t mixed[24];
    memcpy(mixed, texels, 24);
    for (int y = 0; y < 2; y++) for (int x = 0; x < 3; x++) mixed[(y + 1) * 6 + x + 1] = small[y * 3 + x];
    stencils_are(read_level, 0, 6, 4, mixed);
    // The first level at another size: the image is made for it, the second level kept outside.
    glTexImage2D(GL_TEXTURE_2D, 0, GL_STENCIL_INDEX8, W, H, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    stencils_are(read_level, 0, W, H, texels);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_STENCIL_INDEX8, 6, 4, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, mixed);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    stencils_are(read_level, 1, 3, 2, small);

    // What a level says of itself.
    GLint v = 0;
    p_glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &v);
    SAME(v, GL_STENCIL_INDEX8);
    p_glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_STENCIL_SIZE, &v);
    SAME(v, 8);
    p_glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_DEPTH_SIZE, &v);
    SAME(v, 0);
    p_glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_RED_SIZE, &v);
    SAME(v, 0);

    // A copy into immutable storage, then a draw's stencil over its left half and a clear of the rest.
    glBindTexture(GL_TEXTURE_2D, t[1]);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_STENCIL_INDEX8, 6, 4);
    nearest(GL_TEXTURE_2D);
    copy(t[0], GL_TEXTURE_2D, 0, 0, 0, 0, t[1], GL_TEXTURE_2D, 0, 0, 0, 0, 6, 4, 1);
    NO_ERROR();
    stencils_are(read_level, 0, 6, 4, mixed);
    GLuint f = framebuffer(), color = 0, paint = program_of(cover, "#version 310 es\nprecision highp float;\nout vec4 c;\nvoid main() { c = vec4(1); }\n");
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 6, 4);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t[1], 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_TEXTURE_2D, t[1], 0);
    SAME(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, 6, 4);
    glUseProgram(paint);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 77, 0xff);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 3, 4);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glScissor(3, 0, 3, 2);
    glClearStencil(5);
    glClear(GL_STENCIL_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    NO_ERROR();
    for (int k = 0; k < 24; k++) { if (k % 6 < 3) mixed[k] = 77; else if (k / 6 < 2) mixed[k] = 5; }
    stencils_are(read_level, 0, 6, 4, mixed);

    // An array's layers.
    uint32_t got[W * H * 2][4];
    glBindTexture(GL_TEXTURE_2D_ARRAY, t[2]);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_STENCIL_INDEX8, W, H, 2, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, texels);
    nearest(GL_TEXTURE_2D_ARRAY);
    run(read_array, W, H, 2);
    read_results(got, sizeof got);
    for (int k = 0; k < W * H * 2; k++) SAME(got[k][0], texels[k]);

    // Four samples, the stencil of two of them written.
    GLuint read_samples = program_of(NULL, "#version 310 es\nlayout(local_size_x = 1) in;\nuniform highp usampler2DMS s;\nlayout(std430, binding = 0) buffer B { uvec4 texels[]; };\n"
        "void main() { ivec2 g = ivec2(gl_GlobalInvocationID); texels[g.y * 8 + g.x] = uvec4(texelFetch(s, g, 0).r, texelFetch(s, g, 1).r, texelFetch(s, g, 2).r, texelFetch(s, g, 3).r); }\n");
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, t[3]);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, 4, GL_STENCIL_INDEX8, W, H, GL_TRUE);
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_TEXTURE_2D_MULTISAMPLE, t[3], 0);
    SAME(glCheckFramebufferStatus(GL_FRAMEBUFFER), GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, W, H);
    glClear(GL_STENCIL_BUFFER_BIT);
    glUseProgram(paint);
    glEnable(GL_STENCIL_TEST);
    glEnable(GL_SAMPLE_MASK);
    p_glSampleMaski(0, 10);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_SAMPLE_MASK);
    glDisable(GL_STENCIL_TEST);
    p_glSampleMaski(0, 0xffffffffu);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    run(read_samples, W, H, 1);
    read_results(got, sizeof(got) / 2);
    for (int k = 0; k < W * H; k++) for (int s = 0; s < 4; s++) SAME(got[k][s], s % 2 ? 77 : 5);

    // Other client data, a volume, and mipmaps made of it are refused.
    glBindTexture(GL_TEXTURE_2D, t[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_STENCIL_INDEX8, 4, 4, 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, 4, 4, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glGenerateMipmap(GL_TEXTURE_2D);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindTexture(GL_TEXTURE_3D, t[3] + 100);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_STENCIL_INDEX8, 4, 4, 2, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glDeleteTextures(4, t);
    glDeleteFramebuffers(1, &f);
    glDeleteRenderbuffers(1, &color);
    NO_ERROR();
}

// An ES 3.0 context has none of it.
static void refused(void) {
    GLint v = 0;
    glEnable(GL_SAMPLE_MASK);
    ERROR_IS(GL_INVALID_ENUM);
    glGetIntegerv(GL_MAX_SAMPLE_MASK_WORDS, &v);
    ERROR_IS(GL_INVALID_ENUM);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
    ERROR_IS(GL_INVALID_ENUM);
    p_glSampleMaski(0, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX);
    ERROR_IS(GL_INVALID_ENUM);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_STENCIL_INDEX8, 4, 4, 0, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, NULL);
    ERROR_IS(GL_INVALID_ENUM);
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_STENCIL_INDEX8, 4, 4);
    ERROR_IS(GL_INVALID_ENUM);
    glDeleteTextures(1, &t);
    glGetInternalformativ(GL_RENDERBUFFER, GL_R32UI, GL_NUM_SAMPLE_COUNTS, 1, &v);
    NO_ERROR();
    SAME(v, 0);
}

int main(void) {
#define LOAD(type, name) p_##name = (type)eglGetProcAddress(#name); EXPECT(p_##name);
    COMMANDS(LOAD)
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_ES_API));
    EGLConfig config;
    EGLint count = 0;
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_RED_SIZE, 8, EGL_NONE};
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    EGLSurface surface = eglCreatePbufferSurface(display, config, (EGLint[]){EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE});
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE});
    EXPECT(surface && context && eglMakeCurrent(display, surface, surface, context));
    GLuint vertices = 0;
    glGenVertexArrays(1, &vertices);
    glBindVertexArray(vertices);
    glGenBuffers(1, &results);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    glBufferData(GL_SHADER_STORAGE_BUFFER, W * H * 4 * 16, NULL, GL_DYNAMIC_READ);
    multisample();
    stencil_texturing();
    stencil_indices();
    EGLContext older = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE});
    EXPECT(older && eglMakeCurrent(display, surface, surface, older));
    refused();
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(display);
    puts("ok");
    return 0;
}
