// Tezhip's framebuffers of ES 3.0 and GL 3.3 core, every pixel checked against values
// computed here. In an ES 3.0 context: a framebuffer of four color slots of three kinds (a
// texture's level 0, another's level 1, an unsigned integer texture, a 2D array's layer 2) and a depth-stencil
// renderbuffer; draws through glDrawBuffers with a slot off; glClearBuffer of each kind, scissored and whole; glClear
// through a color mask across the slots; depth and stencil cleared apart and tested; the read and draw framebuffers
// bound apart; a 3D texture's slice drawn; completeness; the attachment queries; and the errors. In a 3.3 core context:
// gl_FragColor broadcast to every draw buffer and gl_FragData's elements to theirs, fragment colors mapped to other
// attachments, glDrawBuffer, a float slot blended beside an integer one, 1D and 3D attachments, the draw buffer
// completeness rule, and the default framebuffer's draw buffer GL_NONE.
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

// Desktop GL's (GL/glcorearb.h's; this test includes ES 3.0's header alone).
#define GL_TEXTURE_1D_ 0x0DE0
#define GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER_ 0x8CDB
#define GL_BACK_LEFT_ 0x0402
typedef void (*DrawBuffer)(GLenum);
typedef void (*FramebufferTexture1D)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef void (*FramebufferTexture3D)(GLenum, GLenum, GLenum, GLuint, GLint, GLint);
typedef void (*TexImage1D)(GLenum, GLint, GLint, GLsizei, GLint, GLenum, GLenum, const void *);

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

// The read framebuffer's read buffer, `w` by `h` from the corner, against `expected` (one value for all when `one`).
static void expect_pixels(int w, int h, const uint32_t *expected, int one, int line) {
    uint32_t got[64 * 64];
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum e = glGetError();
    if (e != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, e); exit(1); }
    for (int i = 0; i < w * h; i++) {
        uint32_t want = one ? expected[0] : expected[i];
        if (got[i] != want) {
            fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % w, i / w, got[i], want);
            exit(1);
        }
    }
}

static void expect_all(int w, int h, uint32_t value, int line) { expect_pixels(w, h, &value, 1, line); }

// Attachment `buffer` of the bound read framebuffer (its read buffer set to it) against one value.
static void expect_slot(GLenum buffer, int w, int h, uint32_t value, int line) {
    glReadBuffer(buffer);
    expect_all(w, h, value, line);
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
        if (!compiled) {
            char log[4096];
            glGetShaderInfoLog(shader, sizeof log, NULL, log);
            fprintf(stderr, "a shader did not compile:\n%s\n%s\n", texts[k], log);
            exit(1);
        }
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "corner");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "a program did not link:\n%s\n", log);
        exit(1);
    }
    glUseProgram(program);
    return program;
}

static GLuint texture_of(GLenum target) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(target, t);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

static void setup_quad(void) {
    static const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint vao = 0, buffer = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);
}

static void draw(void) { glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }

static const char *es_vertex =
    "#version 300 es\nin vec2 corner;\nuniform float z;\nvoid main() { gl_Position = vec4(corner, z, 1.0); }\n";

static GLuint status(GLenum target) { return glCheckFramebufferStatus(target); }

static void es3_phase(void) {
    setup_quad();
    GLint most = 0;
    glGetIntegerv(GL_MAX_DRAW_BUFFERS, &most);
    EXPECT(most == 8);
    glGetIntegerv(GL_MAX_COLOR_ATTACHMENTS, &most);
    EXPECT(most == 8);

    // Four slots: a texture's level 0, another's level 1 (of 32x32), an unsigned integer texture, a 2D array's layer 2
    // (layer 0 holding uploaded texels, which the draws leave).
    GLuint t0 = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    GLuint t1 = texture_of(GL_TEXTURE_2D);
    glTexStorage2D(GL_TEXTURE_2D, 2, GL_RGBA8, 2 * W, 2 * H);
    GLuint t2 = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, W, H, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, NULL);
    GLuint t3 = texture_of(GL_TEXTURE_2D_ARRAY);
    static uint32_t layers[3 * W * H];
    for (int i = 0; i < 3 * W * H; i++) layers[i] = rgba(10, 20, 30, 40);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, W, H, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, layers);
    GLuint ds = 0;
    glGenRenderbuffers(1, &ds);
    glBindRenderbuffer(GL_RENDERBUFFER, ds);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H);
    NO_ERROR();
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t0, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, t1, 1);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, t2, 0);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT3, t3, 0, 2);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, ds);
    NO_ERROR();
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    EXPECT(status(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    const GLenum all[4] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3};
    glDrawBuffers(4, all);
    NO_ERROR();
    GLint value = 0;
    glGetIntegerv(GL_DRAW_BUFFER3, &value);
    EXPECT(value == GL_COLOR_ATTACHMENT3);
    glGetIntegerv(GL_DRAW_BUFFER4, &value);
    EXPECT(value == GL_NONE);
    glViewport(0, 0, W, H);

    // A whole clear of every slot, then the integer slot's own clear.
    glClearColor(0.2f, 0.4f, 0.6f, 0.8f);
    glClear(GL_COLOR_BUFFER_BIT);
    const GLuint integers[4] = {1, 2, 3, 4};
    glClearBufferuiv(GL_COLOR, 2, integers);
    NO_ERROR();
    expect_slot(GL_COLOR_ATTACHMENT0, W, H, rgba(51, 102, 153, 204), __LINE__);
    expect_slot(GL_COLOR_ATTACHMENT1, W, H, rgba(51, 102, 153, 204), __LINE__);
    expect_slot(GL_COLOR_ATTACHMENT3, W, H, rgba(51, 102, 153, 204), __LINE__);

    // A draw with slot 2 off: each other slot its own color.
    const GLenum three[4] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_NONE, GL_COLOR_ATTACHMENT3};
    glDrawBuffers(4, three);
    program_of(es_vertex,
        "#version 300 es\nprecision highp float;\nlayout(location = 0) out vec4 o0;\nlayout(location = 1) out vec4 o1;\n"
        "layout(location = 2) out uvec4 o2;\nlayout(location = 3) out vec4 o3;\n"
        "void main() { o0 = vec4(1.0, 0.0, 0.0, 1.0); o1 = vec4(0.0, 1.0, 0.0, 1.0); o2 = uvec4(70u); o3 = vec4(0.0, 0.0, 1.0, 1.0); }\n");
    draw();
    NO_ERROR();
    expect_slot(GL_COLOR_ATTACHMENT0, W, H, rgba(255, 0, 0, 255), __LINE__);
    expect_slot(GL_COLOR_ATTACHMENT1, W, H, rgba(0, 255, 0, 255), __LINE__);
    expect_slot(GL_COLOR_ATTACHMENT3, W, H, rgba(0, 0, 255, 255), __LINE__);

    // A scissored clear of slot 1 (yellow in the box).
    glDrawBuffers(4, all);
    glEnable(GL_SCISSOR_TEST);
    glScissor(4, 4, 8, 8);
    const GLfloat yellow[4] = {1, 1, 0, 1};
    glClearBufferfv(GL_COLOR, 1, yellow);
    glDisable(GL_SCISSOR_TEST);
    NO_ERROR();
    uint32_t expected[W * H];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            expected[y * W + x] = (x >= 4 && x < 12 && y >= 4 && y < 12) ? rgba(255, 255, 0, 255) : rgba(0, 255, 0, 255);
    glReadBuffer(GL_COLOR_ATTACHMENT1);
    expect_pixels(W, H, expected, 0, __LINE__);

    // glClear through a color mask: green and alpha alone, every float slot (the integer slot keeps its values).
    glColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
    glClearColor(1.0f, 0.2f, 1.0f, 0.6f);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    NO_ERROR();
    expect_slot(GL_COLOR_ATTACHMENT0, W, H, rgba(255, 51, 0, 153), __LINE__);
    for (int i = 0; i < W * H; i++) expected[i] = (expected[i] & 0x0000ffu) | rgba(0, 51, 0, 153);
    glReadBuffer(GL_COLOR_ATTACHMENT1);
    expect_pixels(W, H, expected, 0, __LINE__);
    expect_slot(GL_COLOR_ATTACHMENT3, W, H, rgba(0, 51, 255, 153), __LINE__);

    // Depth and stencil: both cleared, then a box's stencil; a draw passing stencil 3 and depth less than 0.25.
    const GLfloat black[4] = {0, 0, 0, 1};
    glClearBufferfv(GL_COLOR, 0, black);
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.25f, 3);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 8, H);
    const GLint five = 5;
    glClearBufferiv(GL_STENCIL, 0, &five);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_EQUAL, 3, 0xff);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDrawBuffers(1, all);
    GLuint red = program_of(es_vertex, "#version 300 es\nprecision highp float;\nuniform vec4 c;\nout vec4 o;\nvoid main() { o = c; }\n");
    GLint z = glGetUniformLocation(red, "z"), c = glGetUniformLocation(red, "c");
    // Window depth 0.4: fails the depth test everywhere.
    glUniform1f(z, -0.2f);
    glUniform4f(c, 1, 0, 0, 1);
    draw();
    // Window depth 0.2: passes it, where the stencil is 3 (the right half).
    glUniform1f(z, -0.6f);
    glUniform4f(c, 0, 1, 0, 1);
    draw();
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_DEPTH_TEST);
    NO_ERROR();
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) expected[y * W + x] = x >= 8 ? rgba(0, 255, 0, 255) : rgba(0, 0, 0, 255);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    expect_pixels(W, H, expected, 0, __LINE__);
    glDrawBuffers(4, all);

    // The read and draw framebuffers apart: the pbuffer cleared while the framebuffer object is read.
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &value);
    EXPECT((GLuint)value == fbo);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &value);
    EXPECT(value == 0);
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glReadBuffer(GL_COLOR_ATTACHMENT3);
    expect_all(W, H, rgba(0, 51, 255, 153), __LINE__);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    expect_all(W, H, rgba(0, 0, 255, 255), __LINE__);
    glGetIntegerv(GL_READ_BUFFER, &value);
    EXPECT(value == GL_BACK);

    // The integer slot (1, 2, 3, 4 since its clear: draws with it off and masked clears left it) and the array's layer 0,
    // sampled onto the pbuffer.
    program_of(es_vertex, "#version 300 es\nprecision highp float;\nuniform highp usampler2D t;\nout vec4 o;\n"
        "void main() { o = vec4(texelFetch(t, ivec2(gl_FragCoord.xy), 0)) / 255.0; }\n");
    glBindTexture(GL_TEXTURE_2D, t2);
    draw();
    expect_all(W, H, rgba(1, 2, 3, 4), __LINE__);
    program_of(es_vertex, "#version 300 es\nprecision highp float;\nuniform highp sampler2DArray t;\nout vec4 o;\n"
        "void main() { o = texelFetch(t, ivec3(gl_FragCoord.xy, 0), 0); }\n");
    glBindTexture(GL_TEXTURE_2D_ARRAY, t3);
    draw();
    expect_all(W, H, rgba(10, 20, 30, 40), __LINE__);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);

    // The attachment queries.
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &value);
    EXPECT(value == GL_UNSIGNED_INT);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &value);
    EXPECT(value == GL_UNSIGNED_NORMALIZED);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &value);
    EXPECT(value == 8);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL, &value);
    EXPECT(value == 1);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT3, GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LAYER, &value);
    EXPECT(value == 2);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING, &value);
    EXPECT(value == GL_LINEAR);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &value);
    EXPECT((GLuint)value == ds);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &value);
    EXPECT(value == 24);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE, &value);
    EXPECT(value == 8);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &value);
    ERROR_IS(GL_INVALID_OPERATION);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT5, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &value);
    ERROR_IS(GL_INVALID_OPERATION);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT5, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &value);
    EXPECT(value == GL_NONE);
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_BACK, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &value);
    EXPECT(value == GL_FRAMEBUFFER_DEFAULT);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_BACK, GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE, &value);
    EXPECT(value == 8);
    NO_ERROR();

    // An sRGB attachment's encoding.
    GLuint srgb = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    GLuint other = 0;
    glGenFramebuffers(1, &other);
    glBindFramebuffer(GL_FRAMEBUFFER, other);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, srgb, 0);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING, &value);
    EXPECT(value == GL_SRGB);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);

    // Completeness: sizes may differ (ES 3.0 draws where all are); three-component floats do not render (es32_float.c has those that do); luminance does
    // not; separate depth and stencil images are not supported; a layer past the array's; nothing attached.
    GLuint small = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W / 2, H / 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, small, 0);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    GLuint f32 = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB32F, W, H, 0, GL_RGB, GL_FLOAT, NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, f32, 0);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
    GLuint luminance = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, W, H, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, luminance, 0);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
    glClear(GL_COLOR_BUFFER_BIT);
    ERROR_IS(GL_INVALID_FRAMEBUFFER_OPERATION);
    // A mutable texture attached at a level other than its base: complete once it is mipmap complete: levels 0, 1 and
    // 3 of four, then level 2 defined.
    GLuint levels = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexImage2D(GL_TEXTURE_2D, 3, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 3);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, levels, 1);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
    glTexImage2D(GL_TEXTURE_2D, 2, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0);
    GLuint rb[2] = {0, 0};
    glGenRenderbuffers(2, rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, W, H);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_STENCIL_INDEX8, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[0]);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_UNSUPPORTED);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, t3, 0, 3);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, 0, 0, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
    NO_ERROR();

    // A 3D texture's slice 1 drawn and read; slices 0 and 2 keep their texels.
    GLuint volume = texture_of(GL_TEXTURE_3D);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, W, H, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, layers);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, volume, 0, 1);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glDrawBuffers(1, all);
    glUseProgram(red);
    glUniform1f(z, 0.0f);
    glUniform4f(c, 1, 0, 1, 1);
    draw();
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    expect_all(W, H, rgba(255, 0, 255, 255), __LINE__);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, volume, 0, 2);
    expect_all(W, H, rgba(10, 20, 30, 40), __LINE__);

    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    const GLenum second[1] = {GL_COLOR_ATTACHMENT1};
    glDrawBuffers(1, second);
    ERROR_IS(GL_INVALID_OPERATION);
    const GLenum back[1] = {GL_BACK};
    glDrawBuffers(1, back);
    ERROR_IS(GL_INVALID_OPERATION);
    GLenum nine[9];
    for (int i = 0; i < 9; i++) nine[i] = GL_NONE;
    glDrawBuffers(9, nine);
    ERROR_IS(GL_INVALID_VALUE);
    glReadBuffer(GL_COLOR_ATTACHMENT0 + 8);
    ERROR_IS(GL_INVALID_OPERATION);
    glReadBuffer(GL_BACK);
    ERROR_IS(GL_INVALID_OPERATION);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + 8, GL_TEXTURE_2D, t0, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t0, 0, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t3, 0, -1);
    ERROR_IS(GL_INVALID_VALUE);
    glClearBufferfv(GL_COLOR, 8, yellow);
    ERROR_IS(GL_INVALID_VALUE);
    glClearBufferiv(GL_DEPTH, 0, &five);
    ERROR_IS(GL_INVALID_ENUM);
    glClearBufferuiv(GL_STENCIL, 0, integers);
    ERROR_IS(GL_INVALID_ENUM);
    glClearBufferfi(GL_DEPTH_STENCIL, 1, 0.5f, 0);
    ERROR_IS(GL_INVALID_VALUE);
    glClearBufferfv(GL_DEPTH, 1, yellow);
    ERROR_IS(GL_INVALID_VALUE);
    glReadBuffer(GL_NONE);
    uint32_t pixel = 0;
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    const GLenum attachment0[1] = {GL_COLOR_ATTACHMENT0};
    glDrawBuffers(1, attachment0);
    ERROR_IS(GL_INVALID_OPERATION);
    const GLenum two[2] = {GL_BACK, GL_NONE};
    glDrawBuffers(2, two);
    ERROR_IS(GL_INVALID_OPERATION);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER + 7, 0);
    ERROR_IS(GL_INVALID_ENUM);
    // The default framebuffer's draw buffer GL_NONE: a clear leaves its color.
    const GLenum none[1] = {GL_NONE};
    glDrawBuffers(1, none);
    glClearColor(1, 1, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawBuffers(1, back);
    NO_ERROR();
    expect_all(W, H, rgba(10, 20, 30, 40), __LINE__);

    glDeleteFramebuffers(1, &fbo);
    glDeleteFramebuffers(1, &other);
}

static const char *core_vertex = "#version 330 core\nin vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0); }\n";

static void core_phase(void) {
    setup_quad();
    DrawBuffer draw_buffer = (DrawBuffer)eglGetProcAddress("glDrawBuffer");
    FramebufferTexture1D framebuffer_texture_1d = (FramebufferTexture1D)eglGetProcAddress("glFramebufferTexture1D");
    FramebufferTexture3D framebuffer_texture_3d = (FramebufferTexture3D)eglGetProcAddress("glFramebufferTexture3D");
    TexImage1D tex_image_1d = (TexImage1D)eglGetProcAddress("glTexImage1D");
    EXPECT(draw_buffer && framebuffer_texture_1d && framebuffer_texture_3d && tex_image_1d);
    glViewport(0, 0, W, H);
    GLuint t[3];
    for (int k = 0; k < 3; k++) {
        t[k] = texture_of(GL_TEXTURE_2D);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    for (int k = 0; k < 3; k++) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + k, GL_TEXTURE_2D, t[k], 0);
    const GLenum all[3] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2};
    glDrawBuffers(3, all);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);

    // GLSL 1.30's gl_FragColor goes to every draw buffer; gl_FragData's elements to theirs.
    program_of("#version 130\nin vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0); }\n",
        "#version 130\nvoid main() { gl_FragColor = vec4(0.2, 0.4, 0.6, 0.8); }\n");
    draw();
    NO_ERROR();
    for (int k = 0; k < 3; k++) expect_slot(GL_COLOR_ATTACHMENT0 + k, W, H, rgba(51, 102, 153, 204), __LINE__);
    program_of("#version 130\nin vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0); }\n",
        "#version 130\nvoid main() { gl_FragData[0] = vec4(1.0, 0.0, 0.0, 1.0); gl_FragData[1] = vec4(0.0, 1.0, 0.0, 1.0);\n"
        " gl_FragData[2] = vec4(0.0, 0.0, 1.0, 1.0); }\n");
    draw();
    expect_slot(GL_COLOR_ATTACHMENT0, W, H, rgba(255, 0, 0, 255), __LINE__);
    expect_slot(GL_COLOR_ATTACHMENT1, W, H, rgba(0, 255, 0, 255), __LINE__);
    expect_slot(GL_COLOR_ATTACHMENT2, W, H, rgba(0, 0, 255, 255), __LINE__);

    // Fragment colors to other attachments: 0 to attachment 2, 1 to attachment 0 (1 left).
    const GLenum mapped[2] = {GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT0};
    glDrawBuffers(2, mapped);
    NO_ERROR();
    program_of(core_vertex, "#version 330 core\nlayout(location = 0) out vec4 a;\nlayout(location = 1) out vec4 b;\n"
        "void main() { a = vec4(1.0, 1.0, 0.0, 1.0); b = vec4(0.0, 1.0, 1.0, 1.0); }\n");
    draw();
    expect_slot(GL_COLOR_ATTACHMENT2, W, H, rgba(255, 255, 0, 255), __LINE__);
    expect_slot(GL_COLOR_ATTACHMENT0, W, H, rgba(0, 255, 255, 255), __LINE__);
    expect_slot(GL_COLOR_ATTACHMENT1, W, H, rgba(0, 255, 0, 255), __LINE__);
    const GLenum twice[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT0};
    glDrawBuffers(2, twice);
    ERROR_IS(GL_INVALID_OPERATION);
    // glDrawBuffer: fragment color 0 to attachment 1.
    draw_buffer(GL_COLOR_ATTACHMENT1);
    NO_ERROR();
    draw();
    expect_slot(GL_COLOR_ATTACHMENT1, W, H, rgba(255, 255, 0, 255), __LINE__);
    // A draw buffer naming an attachment point with nothing attached: complete (GL 4.1's rule, which KHR-GL33 expects of
    // 3.3 contexts), its draws written nowhere.
    const GLenum missing[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT5};
    glDrawBuffers(2, missing);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    draw();
    NO_ERROR();

    // A float slot blended (one plus one) beside an integer slot, which blending leaves.
    GLuint half = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, W, H, 0, GL_RGBA, GL_FLOAT, NULL);
    GLuint whole = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, W, H, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, NULL);
    GLuint blended = 0;
    glGenFramebuffers(1, &blended);
    glBindFramebuffer(GL_FRAMEBUFFER, blended);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, half, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, whole, 0);
    glDrawBuffers(2, all);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    const GLfloat zero[4] = {0, 0, 0, 0};
    glClearBufferfv(GL_COLOR, 0, zero);
    const GLuint nothing[4] = {0, 0, 0, 0};
    glClearBufferuiv(GL_COLOR, 1, nothing);
    program_of(core_vertex, "#version 330 core\nlayout(location = 0) out vec4 a;\nlayout(location = 1) out uvec4 b;\n"
        "void main() { a = vec4(0.251, 0.125, 0.502, 0.251); b = uvec4(5u, 6u, 7u, 8u); }\n");
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    draw();
    draw();
    glDisable(GL_BLEND);
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    program_of(core_vertex, "#version 330 core\nuniform sampler2D t;\nout vec4 o;\nvoid main() { o = texelFetch(t, ivec2(gl_FragCoord.xy), 0); }\n");
    glBindTexture(GL_TEXTURE_2D, half);
    draw();
    expect_all(W, H, rgba(128, 64, 255, 128), __LINE__);
    program_of(core_vertex, "#version 330 core\nuniform usampler2D t;\nout vec4 o;\n"
        "void main() { o = vec4(texelFetch(t, ivec2(gl_FragCoord.xy), 0)) / 255.0; }\n");
    glBindTexture(GL_TEXTURE_2D, whole);
    draw();
    expect_all(W, H, rgba(5, 6, 7, 8), __LINE__);

    // A 1D texture and a 3D texture's slice as attachments.
    GLuint line = texture_of(GL_TEXTURE_1D_);
    tex_image_1d(GL_TEXTURE_1D_, 0, GL_RGBA8, W, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    GLuint volume = texture_of(GL_TEXTURE_3D);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, W, H, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    GLuint shapes = 0;
    glGenFramebuffers(1, &shapes);
    glBindFramebuffer(GL_FRAMEBUFFER, shapes);
    framebuffer_texture_1d(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_1D_, line, 0);
    framebuffer_texture_3d(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_3D, volume, 0, 1);
    glDrawBuffers(2, all);
    EXPECT(status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    program_of(core_vertex, "#version 330 core\nlayout(location = 0) out vec4 a;\nlayout(location = 1) out vec4 b;\n"
        "void main() { a = vec4(1.0, 0.0, 0.0, 1.0); b = vec4(0.0, 0.0, 1.0, 1.0); }\n");
    draw();
    NO_ERROR();
    expect_slot(GL_COLOR_ATTACHMENT0, W, 1, rgba(255, 0, 0, 255), __LINE__);
    expect_slot(GL_COLOR_ATTACHMENT1, W, 1, rgba(0, 0, 255, 255), __LINE__);

    // The default framebuffer's draw buffer GL_NONE: draws leave its color.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0.0f, 0.2f, 0.4f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    draw_buffer(GL_NONE);
    draw();
    draw_buffer(GL_BACK);
    NO_ERROR();
    expect_all(W, H, rgba(0, 51, 102, 255), __LINE__);
    GLint value = 0;
    glGetIntegerv(GL_DRAW_BUFFER0, &value);
    EXPECT(value == GL_BACK);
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
    puts("gl_framebuffers: ok");
    return 0;
}
