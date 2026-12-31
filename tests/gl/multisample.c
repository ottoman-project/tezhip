// Tezhip's multisampled renderbuffers of ES 3.0 and GL 3.3 core, checked after resolving.
// In an ES 3.0 context: glRenderbufferStorageMultisample's sample counts (2 and 4, the next taken)
// and errors, glGetInternalformativ, completeness across sample counts, the sample queries, a triangle's edge resolved to
// values between its colors, a clear, a depth test and sample coverage on 4 samples, and what a multisampled framebuffer
// refuses (reads, copies, resolves of other rectangles or formats, multisampled draw framebuffers, depth). In a 3.3 core
// context: an unsigned integer image resolved (one sample's values; refused on host Vulkan, a recorded deviation); multisample
// textures (glTexImage2DMultisample and 3DMultisample) drawn into and read by texelFetch of each sample, the samples'
// average matching the resolve, an array's layer, an integer texture's samples, glGetMultisamplefv, the level queries,
// completeness across fixed sample locations, and the errors.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected 0x%x\n", __FILE__, __LINE__, e, (wanted)); exit(1); } } while (0)
#define W 16
#define H 16
#define GL_MAX_INTEGER_SAMPLES_ 0x9110

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

static GLuint renderbuffer_of(GLsizei samples, GLenum internal) {
    GLuint rb = 0;
    glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, internal, W, H);
    NO_ERROR();
    return rb;
}

static GLuint framebuffer_of(GLuint color, GLuint depth) {
    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    if (depth) glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
    return fb;
}

static GLuint program_of(const char *vs_text, const char *fs_text) {
    const char *texts[2] = {vs_text, fs_text};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        GLint compiled = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        EXPECT(compiled);
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "corner");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    glUseProgram(program);
    return program;
}

// Resolves the multisampled framebuffer `from` into `to` and reads it.
static void resolve_read(GLuint from, GLuint to, uint32_t *out) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, to);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out);
    NO_ERROR();
}

static void es3_phase(void) {
    GLint value = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &value);
    EXPECT(value == 4);
    // Sample counts: the next one taken.
    GLuint rb = renderbuffer_of(1, GL_RGBA8);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_SAMPLES, &value);
    EXPECT(value == 2);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 3, GL_RGBA8, W, H);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_SAMPLES, &value);
    EXPECT(value == 4);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 0, GL_RGBA8, W, H);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_SAMPLES, &value);
    EXPECT(value == 0);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 5, GL_RGBA8, W, H);
    ERROR_IS(GL_INVALID_OPERATION);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 2, GL_RGBA8UI, W, H);
    ERROR_IS(GL_INVALID_OPERATION);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, -1, GL_RGBA8, W, H);
    ERROR_IS(GL_INVALID_VALUE);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 2, GL_RGBA, W, H);
    ERROR_IS(GL_INVALID_ENUM);
    glDeleteRenderbuffers(1, &rb);
    GLint counts[4] = {0, 0, 0, 0};
    glGetInternalformativ(GL_RENDERBUFFER, GL_RGBA8, GL_NUM_SAMPLE_COUNTS, 1, &value);
    EXPECT(value == 2);
    glGetInternalformativ(GL_RENDERBUFFER, GL_RGBA8, GL_SAMPLES, 4, counts);
    EXPECT(counts[0] == 4 && counts[1] == 2 && counts[2] == 0);
    glGetInternalformativ(GL_RENDERBUFFER, GL_RGBA8UI, GL_NUM_SAMPLE_COUNTS, 1, &value);
    EXPECT(value == 0);
    glGetInternalformativ(GL_TEXTURE_2D, GL_RGBA8, GL_SAMPLES, 4, counts);
    ERROR_IS(GL_INVALID_ENUM);
    NO_ERROR();

    // Completeness: one sample count.
    GLuint color = renderbuffer_of(4, GL_RGBA8);
    GLuint depth = renderbuffer_of(4, GL_DEPTH24_STENCIL8);
    GLuint single_depth = renderbuffer_of(0, GL_DEPTH24_STENCIL8);
    GLuint ms = framebuffer_of(color, single_depth);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glGetIntegerv(GL_SAMPLES, &value);
    EXPECT(value == 4);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &value);
    EXPECT(value == 1);
    GLuint resolved = framebuffer_of(renderbuffer_of(0, GL_RGBA8), 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glGetIntegerv(GL_SAMPLES, &value);
    EXPECT(value == 0);

    // A clear, then a green triangle's edge on red: pixels well inside and outside whole, some on its edge between.
    GLuint vao = 0, buffer = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    static const float shapes[14] = {-1, -1, 1, -1, -1, 1, 1, 1, -1, -1, 1, -1, -1, 1};
    glBufferData(GL_ARRAY_BUFFER, sizeof shapes, shapes, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);
    GLuint p = program_of("#version 300 es\nin vec2 corner;\nuniform float z;\nvoid main() { gl_Position = vec4(corner, z, 1.0); }\n",
        "#version 300 es\nprecision highp float;\nuniform vec4 c;\nout vec4 o;\nvoid main() { o = c; }\n");
    GLint z = glGetUniformLocation(p, "z"), c = glGetUniformLocation(p, "c");
    glBindFramebuffer(GL_FRAMEBUFFER, ms);
    glViewport(0, 0, W, H);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    uint32_t got[W * H];
    resolve_read(ms, resolved, got);
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(255, 0, 0, 255));
    glBindFramebuffer(GL_FRAMEBUFFER, ms);
    glUniform4f(c, 0, 1, 0, 1);
    glUniform1f(z, 0);
    glDrawArrays(GL_TRIANGLES, 4, 3);
    resolve_read(ms, resolved, got);
    EXPECT(got[1 * W + 1] == rgba(0, 255, 0, 255) && got[14 * W + 14] == rgba(255, 0, 0, 255));
    int between = 0;
    for (int x = 0; x < W; x++) {
        unsigned g = (got[(W - 1 - x) * W + x] >> 8) & 255;
        if (g > 0 && g < 255) between = 1;
    }
    EXPECT(between);

    // A depth test on 4 samples: a far blue quad behind the near green triangle shows outside it alone.
    glBindFramebuffer(GL_FRAMEBUFFER, ms);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glUniform1f(z, -0.5f);
    glUniform4f(c, 0, 1, 0, 1);
    glDrawArrays(GL_TRIANGLES, 4, 3);
    glUniform1f(z, 0.5f);
    glUniform4f(c, 0, 0, 1, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_DEPTH_TEST);
    resolve_read(ms, resolved, got);
    EXPECT(got[1 * W + 1] == rgba(0, 255, 0, 255) && got[14 * W + 14] == rgba(0, 0, 255, 255));

    // Sample coverage of half the samples: blue over the black clear resolves to half blue.
    glBindFramebuffer(GL_FRAMEBUFFER, ms);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SAMPLE_COVERAGE);
    glSampleCoverage(0.5f, GL_FALSE);
    glUniform1f(z, 0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_SAMPLE_COVERAGE);
    resolve_read(ms, resolved, got);
    for (int i = 0; i < W * H; i++) {
        unsigned b = (got[i] >> 16) & 255;
        if (b < 126 || b > 129 || (got[i] & 0xffff) != 0) { fprintf(stderr, "coverage pixel %d: %08x\n", i, got[i]); exit(1); }
    }

    // What a multisampled framebuffer refuses.
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ms);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    ERROR_IS(GL_INVALID_OPERATION);
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 0, 0, W, H, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W / 2, H / 2, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    ERROR_IS(GL_INVALID_OPERATION);
    // Depth from a multisampled framebuffer into one with depth: resolved on Metal (tests/gl/blits.c checks the values),
    // refused on host Vulkan; without depth, skipped.
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, single_depth);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    const char *route = getenv("TEZHIP_GL_TARGET");
    if (route && strcmp(route, "vulkan") == 0) ERROR_IS(GL_INVALID_OPERATION); else NO_ERROR();
    glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
    GLuint other = framebuffer_of(renderbuffer_of(0, GL_RGB565), 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ms);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, other);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, resolved);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ms);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    ERROR_IS(GL_INVALID_OPERATION);
    // A scissored resolve: the box alone (rectangles alike).
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved);
    const GLfloat white[4] = {1, 1, 1, 1};
    glClearBufferfv(GL_COLOR, 0, white);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ms);
    glEnable(GL_SCISSOR_TEST);
    glScissor(2, 2, 4, 4);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glDisable(GL_SCISSOR_TEST);
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, resolved);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int inside = x >= 2 && x < 6 && y >= 2 && y < 6;
            uint32_t v = got[y * W + x];
            EXPECT(inside ? ((v >> 16) & 255) >= 126 && ((v >> 16) & 255) <= 129 : v == rgba(255, 255, 255, 255));
        }
}

static const char *core_vertex = "#version 330 core\nin vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0); }\n";
typedef void (*TexImage2DMultisample)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean);
typedef void (*TexImage3DMultisample)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei, GLboolean);
typedef void (*GetMultisamplefv)(GLenum, GLuint, GLfloat *);
typedef void (*GetTexLevelParameteriv)(GLenum, GLint, GLenum, GLint *);
#define GL_TEXTURE_1D_ 0x0DE0
#define GL_TEXTURE_1D_ARRAY_ 0x8C18
#define GL_TEXTURE_RECTANGLE_ 0x84F5
#define GL_TEXTURE_WIDTH_ 0x1000
#define GL_TEXTURE_HEIGHT_ 0x1001
#define GL_TEXTURE_DEPTH_ 0x8071
typedef void (*TexStorage1D)(GLenum, GLsizei, GLenum, GLsizei);
typedef void (*TexStorage2DMultisample)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean);
typedef void (*TexStorage3DMultisample)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei, GLboolean);
#define GL_TEXTURE_2D_MULTISAMPLE_ 0x9100
#define GL_TEXTURE_2D_MULTISAMPLE_ARRAY_ 0x9102
#define GL_TEXTURE_BINDING_2D_MULTISAMPLE_ 0x9104
#define GL_TEXTURE_SAMPLES_ 0x9106
#define GL_SAMPLE_POSITION_ 0x8E50

// Core's GL_ARB_texture_storage and GL_ARB_texture_storage_multisample: both listed; immutable multisample images
// drawn and fetched; 1D array and rectangle storage; their errors.
static void storage_phase(void) {
    TexStorage1D storage_1d = (TexStorage1D)eglGetProcAddress("glTexStorage1D");
    TexStorage2DMultisample storage_2d = (TexStorage2DMultisample)eglGetProcAddress("glTexStorage2DMultisample");
    TexStorage3DMultisample storage_3d = (TexStorage3DMultisample)eglGetProcAddress("glTexStorage3DMultisample");
    EXPECT(storage_1d && storage_2d && storage_3d);
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    int listed = 0;
    for (GLint i = 0; i < count; i++) {
        const char *name = (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)i);
        if (strcmp(name, "GL_ARB_texture_storage") == 0 || strcmp(name, "GL_ARB_texture_storage_multisample") == 0) listed++;
    }
    EXPECT(listed == 2);
    GLuint ms = 0;
    glGenTextures(1, &ms);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE_, ms);
    storage_2d(GL_TEXTURE_2D_MULTISAMPLE_, 4, GL_RGBA, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_ENUM);
    storage_2d(GL_TEXTURE_2D_MULTISAMPLE_, 4, GL_RGBA8, 0, H, GL_TRUE);
    ERROR_IS(GL_INVALID_VALUE);
    storage_2d(GL_TEXTURE_2D_MULTISAMPLE_, 4, GL_RGBA8, W, H, GL_TRUE);
    NO_ERROR();
    GLint value = 0;
    glGetTexParameteriv(GL_TEXTURE_2D_MULTISAMPLE_, GL_TEXTURE_IMMUTABLE_FORMAT, &value);
    EXPECT(value == 1);
    storage_2d(GL_TEXTURE_2D_MULTISAMPLE_, 4, GL_RGBA8, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_OPERATION);
    TexImage2DMultisample image_2d = (TexImage2DMultisample)eglGetProcAddress("glTexImage2DMultisample");
    image_2d(GL_TEXTURE_2D_MULTISAMPLE_, 4, GL_RGBA8, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_OPERATION);
    // Drawn blue and fetched sample by sample.
    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE_, ms, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint resolved = framebuffer_of(renderbuffer_of(0, GL_RGBA8), 0);
    uint32_t pixels[W * H];
    resolve_read(fb, resolved, pixels);
    for (int i = 0; i < W * H; i++) EXPECT(pixels[i] == rgba(0, 0, 255, 255));
    // An array of 2 layers; its depth checked.
    GLuint array = 0;
    glGenTextures(1, &array);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_, array);
    storage_3d(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_, 4, GL_RGBA8, W, H, 0, GL_TRUE);
    ERROR_IS(GL_INVALID_VALUE);
    storage_3d(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_, 4, GL_RGBA8, W, H, 2, GL_TRUE);
    NO_ERROR();
    GetTexLevelParameteriv level_parameter = (GetTexLevelParameteriv)eglGetProcAddress("glGetTexLevelParameteriv");
    level_parameter(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_, 0, GL_TEXTURE_DEPTH_, &value);
    EXPECT(value == 2);
    storage_3d(GL_TEXTURE_2D_MULTISAMPLE_, 4, GL_RGBA8, W, H, 2, GL_TRUE);
    ERROR_IS(GL_INVALID_ENUM);
    // 1D storage: levels; a 1D array's height its layers, which do not halve; a rectangle's one level.
    GLuint line = 0;
    glGenTextures(1, &line);
    glBindTexture(GL_TEXTURE_1D_, line);
    storage_1d(GL_TEXTURE_1D_, 3, GL_RGBA8, 8);
    NO_ERROR();
    glGetTexParameteriv(GL_TEXTURE_1D_, GL_TEXTURE_IMMUTABLE_LEVELS, &value);
    EXPECT(value == 3);
    level_parameter(GL_TEXTURE_1D_, 2, GL_TEXTURE_WIDTH_, &value);
    EXPECT(value == 2);
    storage_1d(GL_TEXTURE_2D, 1, GL_RGBA8, 8);
    ERROR_IS(GL_INVALID_ENUM);
    GLuint lines = 0;
    glGenTextures(1, &lines);
    glBindTexture(GL_TEXTURE_1D_ARRAY_, lines);
    glTexStorage2D(GL_TEXTURE_1D_ARRAY_, 3, GL_RGBA8, 8, 5);
    NO_ERROR();
    level_parameter(GL_TEXTURE_1D_ARRAY_, 2, GL_TEXTURE_WIDTH_, &value);
    EXPECT(value == 2);
    level_parameter(GL_TEXTURE_1D_ARRAY_, 2, GL_TEXTURE_HEIGHT_, &value);
    EXPECT(value == 5);
    GLuint rectangle = 0;
    glGenTextures(1, &rectangle);
    glBindTexture(GL_TEXTURE_RECTANGLE_, rectangle);
    glTexStorage2D(GL_TEXTURE_RECTANGLE_, 2, GL_RGBA8, 8, 8);
    ERROR_IS(GL_INVALID_VALUE);
    glTexStorage2D(GL_TEXTURE_RECTANGLE_, 1, GL_RGBA8, 8, 8);
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void textures_phase(void) {
    TexImage2DMultisample image_2d = (TexImage2DMultisample)eglGetProcAddress("glTexImage2DMultisample");
    TexImage3DMultisample image_3d = (TexImage3DMultisample)eglGetProcAddress("glTexImage3DMultisample");
    GetMultisamplefv positions = (GetMultisamplefv)eglGetProcAddress("glGetMultisamplefv");
    GetTexLevelParameteriv level_parameter = (GetTexLevelParameteriv)eglGetProcAddress("glGetTexLevelParameteriv");
    EXPECT(image_2d && image_3d && positions && level_parameter);
    GLuint vao = 0, buffer = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    static const float shapes[14] = {-1, -1, 1, -1, -1, 1, 1, 1, -1, -1, 1, -1, -1, 1};
    glBufferData(GL_ARRAY_BUFFER, sizeof shapes, shapes, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);
    glViewport(0, 0, W, H);

    // A 4-sample texture: red cleared, a green triangle drawn; each sample whole, their average the resolve's.
    GLuint ms = 0;
    glGenTextures(1, &ms);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE_, ms);
    image_2d(GL_TEXTURE_2D_MULTISAMPLE_, 3, GL_RGBA8, W, H, GL_TRUE);
    NO_ERROR();
    GLint value = 0;
    level_parameter(GL_TEXTURE_2D_MULTISAMPLE_, 0, GL_TEXTURE_SAMPLES_, &value);
    EXPECT(value == 4);
    glGetIntegerv(GL_TEXTURE_BINDING_2D_MULTISAMPLE_, &value);
    EXPECT((GLuint)value == ms);
    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE_, ms, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    GLfloat position[2] = {0, 0};
    positions(GL_SAMPLE_POSITION_, 0, position);
    EXPECT(position[0] == 0.375f && position[1] == 0.125f);
    positions(GL_SAMPLE_POSITION_, 4, position);
    ERROR_IS(GL_INVALID_VALUE);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    program_of(core_vertex, "#version 330 core\nout vec4 o;\nvoid main() { o = vec4(0.0, 1.0, 0.0, 1.0); }\n");
    glDrawArrays(GL_TRIANGLES, 4, 3);
    GLuint resolved = framebuffer_of(renderbuffer_of(0, GL_RGBA8), 0);
    uint32_t resolve[W * H];
    resolve_read(fb, resolved, resolve);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    program_of(core_vertex, "#version 330 core\nuniform sampler2DMS t;\nuniform int s;\nout vec4 o;\n"
        "void main() { ivec2 p = ivec2(gl_FragCoord.xy); o = s < 0 ? (texelFetch(t, p, 0) + texelFetch(t, p, 1) + texelFetch(t, p, 2) + texelFetch(t, p, 3)) * 0.25 :"
        " texelFetch(t, p, s); }\n");
    GLuint fetch = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, (GLint *)&fetch);
    GLint s = glGetUniformLocation(fetch, "s");
    uint32_t got[W * H];
    for (int k = 0; k < 4; k++) {
        glUniform1i(s, k);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
        NO_ERROR();
        for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(255, 0, 0, 255) || got[i] == rgba(0, 255, 0, 255));
        EXPECT(got[1 * W + 1] == rgba(0, 255, 0, 255) && got[14 * W + 14] == rgba(255, 0, 0, 255));
    }
    glUniform1i(s, -1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (int i = 0; i < W * H; i++) {
        int dg = (int)((got[i] >> 8) & 255) - (int)((resolve[i] >> 8) & 255);
        if (dg < -1 || dg > 1) { fprintf(stderr, "average pixel %d: %08x, resolve %08x\n", i, got[i], resolve[i]); exit(1); }
    }

    // An array's layer 1 cleared blue, read by its samples.
    GLuint array = 0;
    glGenTextures(1, &array);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_, array);
    image_3d(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_, 2, GL_RGBA8, W, H, 2, GL_TRUE);
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, array, 0, 1);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    const GLfloat blue[4] = {0, 0, 1, 1};
    glClearBufferfv(GL_COLOR, 0, blue);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    program_of(core_vertex, "#version 330 core\nuniform sampler2DMSArray t;\nout vec4 o;\n"
        "void main() { o = texelFetch(t, ivec3(gl_FragCoord.xy, 1), 1); }\n");
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(0, 0, 255, 255));

    // An unsigned integer texture's samples.
    GLuint ints = 0;
    glGenTextures(1, &ints);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE_, ints);
    image_2d(GL_TEXTURE_2D_MULTISAMPLE_, 4, GL_RGBA8UI, W, H, GL_TRUE);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE_, ints, 0);
    const GLuint values[4] = {7, 70, 170, 1};
    glClearBufferuiv(GL_COLOR, 0, values);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    program_of(core_vertex, "#version 330 core\nuniform usampler2DMS t;\nout vec4 o;\n"
        "void main() { o = vec4(texelFetch(t, ivec2(gl_FragCoord.xy), 2)) / 255.0; }\n");
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(7, 70, 170, 1));

    // Completeness across fixed sample locations; the errors.
    GLuint loose = 0;
    glGenTextures(1, &loose);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE_, loose);
    image_2d(GL_TEXTURE_2D_MULTISAMPLE_, 4, GL_RGBA8, W, H, GL_FALSE);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE_, loose, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, renderbuffer_of(4, GL_DEPTH24_STENCIL8));
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE_, ms, 1);
    ERROR_IS(GL_INVALID_VALUE);
    image_2d(GL_TEXTURE_2D_MULTISAMPLE_, 5, GL_RGBA8, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_OPERATION);
    image_2d(GL_TEXTURE_2D_MULTISAMPLE_, 0, GL_RGBA8, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_VALUE);
    image_2d(GL_TEXTURE_2D_MULTISAMPLE_, 4, GL_RGB9_E5, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_ENUM);
    image_2d(GL_TEXTURE_2D, 4, GL_RGBA8, W, H, GL_TRUE);
    ERROR_IS(GL_INVALID_ENUM);
    glTexParameteri(GL_TEXTURE_2D_MULTISAMPLE_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    ERROR_IS(GL_INVALID_ENUM);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    positions(GL_SAMPLE_POSITION_, 0, position);
    ERROR_IS(GL_INVALID_VALUE);
    storage_phase();
}

static void core_phase(void) {
    GLint value = 0;
    glGetIntegerv(GL_MAX_INTEGER_SAMPLES_, &value);
    EXPECT(value == 4);
    // A 4-sample R8 image resolved into RGBA8: core converts (drawn on Metal, refused on host Vulkan).
    const char *route = getenv("TEZHIP_GL_TARGET");
    const int vulkan = route && strcmp(route, "vulkan") == 0;
    GLuint narrow = framebuffer_of(renderbuffer_of(4, GL_R8), 0);
    glClearColor(0.6f, 0.3f, 0.3f, 0.3f);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint wide = framebuffer_of(renderbuffer_of(0, GL_RGBA8), 0);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, narrow);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, wide);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (vulkan) ERROR_IS(GL_INVALID_OPERATION); else NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, wide);
    uint32_t converted[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, converted);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(converted[i] == (vulkan ? 0u : rgba(153, 0, 0, 255)));
    // Blits into multisampled framebuffers (refused on host Vulkan): a single-sampled color (each value to every
    // sample) and depth-stencil, and a 4-sample color copied sample by sample; each resolved and read.
    GLuint plain_color = framebuffer_of(renderbuffer_of(0, GL_RGBA8), renderbuffer_of(0, GL_DEPTH24_STENCIL8));
    glClearColor(0.2f, 0.4f, 0.6f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.25f, 5);
    GLuint ms_target = framebuffer_of(renderbuffer_of(4, GL_RGBA8), renderbuffer_of(4, GL_DEPTH24_STENCIL8));
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 1.0f, 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, plain_color);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ms_target);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    if (vulkan) { ERROR_IS(GL_INVALID_OPERATION); } else {
        NO_ERROR();
        glBlitFramebuffer(0, 0, W, H, 0, 0, W / 2, H / 2, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        ERROR_IS(GL_INVALID_OPERATION);
        GLuint ms_copy = framebuffer_of(renderbuffer_of(4, GL_RGBA8), 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, ms_target);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, ms_copy);
        glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        NO_ERROR();
        GLuint resolved_color = framebuffer_of(renderbuffer_of(0, GL_RGBA8), renderbuffer_of(0, GL_DEPTH24_STENCIL8));
        uint32_t colors[W * H];
        for (int pass = 0; pass < 2; pass++) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, pass == 0 ? ms_target : ms_copy);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved_color);
            glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT | (pass == 0 ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT : 0), GL_NEAREST);
            NO_ERROR();
            glBindFramebuffer(GL_READ_FRAMEBUFFER, resolved_color);
            glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, colors);
            for (int i = 0; i < W * H; i++) EXPECT(colors[i] == rgba(51, 102, 153, 255));
        }
        static float depths[W * H];
        glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
        uint8_t stencils[W * H];
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, W, H, 0x1901, GL_UNSIGNED_BYTE, stencils);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        NO_ERROR();
        for (int i = 0; i < W * H; i++) EXPECT(depths[i] == 0.25f && stencils[i] == 5);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    // An unsigned integer image of 4 samples cleared and resolved: one sample's values.
    GLuint ms = framebuffer_of(renderbuffer_of(4, GL_RGBA8UI), 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    const GLuint values[4] = {3, 30, 300, 3000};
    glClearBufferuiv(GL_COLOR, 0, values);
    GLuint resolved = framebuffer_of(renderbuffer_of(0, GL_RGBA8UI), 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ms);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    // Host Vulkan resolves no integer image (MoltenVK 1.4.1): refused there.
    const char *target = getenv("TEZHIP_GL_TARGET");
    if (target && strcmp(target, "vulkan") == 0) { ERROR_IS(GL_INVALID_OPERATION); textures_phase(); return; }
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, resolved);
    static uint32_t words[W * H * 4];
    glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_UNSIGNED_INT, words);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(words[4 * i] == 3 && words[4 * i + 1] == 30);
    textures_phase();
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR | EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);
    const EGLint es3_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    es3_phase();

    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
    core_phase();

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_multisample: ok");
    return 0;
}
