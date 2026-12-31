// Tezhip's blits, copies into sized formats and invalidation of ES 3.0 and GL 3.3 core,
// every pixel checked against values computed here. In an ES 3.0 context: glBlitFramebuffer of a
// pattern unscaled, mirrored, scaled (nearest; linear over a constant and across an edge), through the scissor box, from a
// rectangle past the source's edge, into two draw buffers, of integers, from and to the pbuffer, and its errors;
// glCopyTexImage2D into sized formats (RGBA8, RGB8, R8, an unsigned integer format, ALPHA through memory) and the ones ES
// 3.0 refuses (other sizes, another encoding, another kind); glInvalidateFramebuffer, a pass after it drawing, its
// invalidation undone by an upload and by another pass, and its errors. In a 3.3 core context: depth and stencil blitted
// (both, and depth alone), scaled, mirrored and multisampled ones drawn (the last refused on host Vulkan), half floats blitted into bytes (clamped)
// and back, an sRGB source decoded, and a 3D texture's slice blitted into.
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

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }
static uint32_t pattern(int x, int y) { return rgba((unsigned)x * 16, (unsigned)y * 16, 77, 255); }

static GLuint texture_of(GLenum target) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(target, t);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

// A framebuffer object of `count` textures of `internal` (W by H, their texels `texels` or none), bound to both targets.
static GLuint framebuffer_of(GLenum internal, GLenum format, GLenum type, const void *texels, GLuint *textures, int count) {
    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    GLenum buffers[4];
    for (int k = 0; k < count; k++) {
        textures[k] = texture_of(GL_TEXTURE_2D);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internal, W, H, 0, format, type, texels);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + k, GL_TEXTURE_2D, textures[k], 0);
        buffers[k] = GL_COLOR_ATTACHMENT0 + k;
    }
    glDrawBuffers(count, buffers);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    NO_ERROR();
    return fb;
}

static void read_all(uint32_t *out) {
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out);
    NO_ERROR();
}

static void expect_pixel(const uint32_t *got, int x, int y, uint32_t want, int line) {
    if (got[y * W + x] != want) { fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, x, y, got[y * W + x], want); exit(1); }
}

static void clear_to(GLuint fb, uint32_t value) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb);
    const GLfloat c[4] = {(GLfloat)(value & 255) / 255.0f, (GLfloat)((value >> 8) & 255) / 255.0f, (GLfloat)((value >> 16) & 255) / 255.0f,
        (GLfloat)(value >> 24) / 255.0f};
    glClearBufferfv(GL_COLOR, 0, c);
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

static void es3_phase(void) {
    setup_quad();
    static uint32_t source_texels[W * H];
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) source_texels[y * W + x] = pattern(x, y);
    GLuint src_tex[1], dst_tex[2];
    GLuint src = framebuffer_of(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, source_texels, src_tex, 1);
    GLuint dst = framebuffer_of(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, NULL, dst_tex, 2);
    const uint32_t gray = rgba(9, 9, 9, 255);
    uint32_t got[W * H];

    // An RGB8 destination keeps its alpha 1: colors of alpha 128 blitted into RGB8 (scaled, linear), then back into
    // RGBA8 unscaled, read alpha 255 there (host Vulkan's blits write the stored alpha).
    GLuint rgb_tex[1], back_tex[1], half_tex[1];
    GLuint rgb = framebuffer_of(GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE, NULL, rgb_tex, 1);
    GLuint back = framebuffer_of(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, NULL, back_tex, 1);
    GLuint half = framebuffer_of(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, NULL, half_tex, 1);
    clear_to(half, rgba(200, 100, 50, 128));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, half);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, rgb);
    glBlitFramebuffer(0, 0, W / 2, H / 2, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, rgb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, back);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, back);
    read_all(got);
    const char *route = getenv("TEZHIP_GL_TARGET");
    const unsigned kept = route && strcmp(route, "vulkan") == 0 ? 128 : 255;
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(200, 100, 50, kept));

    // Unscaled: (2, 3)-(10, 9) to (4, 5).
    clear_to(dst, gray);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src);
    glBlitFramebuffer(2, 3, 10, 9, 4, 5, 12, 11, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, dst);
    read_all(got);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            expect_pixel(got, x, y, (x >= 4 && x < 12 && y >= 5 && y < 11) ? pattern(x - 2, y - 2) : gray, __LINE__);
    // Both draw buffers written.
    glReadBuffer(GL_COLOR_ATTACHMENT1);
    read_all(got);
    expect_pixel(got, 4, 5, pattern(2, 3), __LINE__);
    glReadBuffer(GL_COLOR_ATTACHMENT0);

    // Mirrored in x: (0, 0)-(8, 8) to (8, 0)-(0, 8).
    clear_to(dst, gray);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src);
    glBlitFramebuffer(0, 0, 8, 8, 8, 0, 0, 8, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, dst);
    read_all(got);
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) expect_pixel(got, x, y, pattern(7 - x, y), __LINE__);
    expect_pixel(got, 8, 0, gray, __LINE__);

    // Scaled twice, nearest: (0, 0)-(4, 4) to (0, 0)-(8, 8).
    clear_to(dst, gray);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src);
    glBlitFramebuffer(0, 0, 4, 4, 0, 0, 8, 8, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, dst);
    read_all(got);
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) expect_pixel(got, x, y, pattern(x / 2, y / 2), __LINE__);

    // The scissor box: x below 4 alone.
    clear_to(dst, gray);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 4, H);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, dst);
    read_all(got);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) expect_pixel(got, x, y, x < 4 ? pattern(x, y) : gray, __LINE__);

    // A source past its edge: destination columns mapping outside it are left.
    clear_to(dst, gray);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src);
    glBlitFramebuffer(-4, 0, 12, 8, 0, 0, 16, 8, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, dst);
    read_all(got);
    for (int y = 0; y < 8; y++) for (int x = 0; x < W; x++) expect_pixel(got, x, y, x < 4 ? gray : pattern(x - 4, y), __LINE__);

    // Linear: a constant stays constant; across a black-white edge, some pixel between.
    static uint32_t halves[W * H];
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) halves[y * W + x] = x < W / 2 ? rgba(0, 0, 0, 255) : rgba(255, 255, 255, 255);
    glBindTexture(GL_TEXTURE_2D, src_tex[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, halves);
    clear_to(dst, gray);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src);
    glBlitFramebuffer(0, 0, 4, 4, 0, 0, 8, 8, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBlitFramebuffer(6, 0, 10, 4, 8, 0, 16, 8, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, dst);
    read_all(got);
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) expect_pixel(got, x, y, rgba(0, 0, 0, 255), __LINE__);
    int between = 0;
    for (int x = 8; x < 16; x++) { unsigned r = got[2 * W + x] & 255; if (r > 0 && r < 255) between = 1; }
    EXPECT(between);
    glBindTexture(GL_TEXTURE_2D, src_tex[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, source_texels);

    // From the framebuffer object to the pbuffer, and back.
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    clear_to(dst, gray);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, dst);
    read_all(got);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) expect_pixel(got, x, y, pattern(x, y), __LINE__);

    // Integers: one signedness to itself; linear, and into normalized slots, refused.
    GLuint int_tex[1], int_dst_tex[1];
    GLuint ints = framebuffer_of(GL_RGBA8UI, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, source_texels, int_tex, 1);
    GLuint int_dst = framebuffer_of(GL_RGBA8UI, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, NULL, int_dst_tex, 1);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ints);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, int_dst);
    static uint32_t words[W * H * 4];
    glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_UNSIGNED_INT, words);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(words[4 * i] == (source_texels[i] & 255) && words[4 * i + 1] == ((source_texels[i] >> 8) & 255));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ints);
    glBlitFramebuffer(0, 0, W, H, 0, 0, 2 * W, 2 * H, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    ERROR_IS(GL_INVALID_OPERATION);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, src);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, 0x8000, GL_NEAREST);
    ERROR_IS(GL_INVALID_VALUE);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_LINEAR_MIPMAP_LINEAR);
    ERROR_IS(GL_INVALID_ENUM);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_DEPTH_BUFFER_BIT, GL_LINEAR);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, src);
    glBlitFramebuffer(0, 0, 4, 4, 8, 8, 12, 12, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    ERROR_IS(GL_INVALID_OPERATION);
    GLuint rb[2];
    glGenRenderbuffers(2, rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[0]);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, W, H);
    glBindRenderbuffer(GL_RENDERBUFFER, rb[1]);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H);
    glBindFramebuffer(GL_FRAMEBUFFER, src);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb[0]);
    glBindFramebuffer(GL_FRAMEBUFFER, dst);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[1]);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, src);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    ERROR_IS(GL_INVALID_OPERATION);
    // A buffer neither framebuffer has both of is skipped: stencil from a depth-only framebuffer does nothing.
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, src);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, dst);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
    GLuint empty = 0;
    glGenFramebuffers(1, &empty);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, empty);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    ERROR_IS(GL_INVALID_FRAMEBUFFER_OPERATION);

    // glCopyTexImage2D into sized formats from the pattern.
    glBindFramebuffer(GL_FRAMEBUFFER, src);
    const GLenum fine[3] = {GL_RGBA8, GL_RGB8, GL_R8};
    const uint32_t keep[3] = {0xffffffffu, 0x00ffffffu, 0x000000ffu};
    const uint32_t fill[3] = {0, 0xff000000u, 0xff000000u};
    for (int k = 0; k < 3; k++) {
        GLuint copy = texture_of(GL_TEXTURE_2D);
        glCopyTexImage2D(GL_TEXTURE_2D, 0, fine[k], 0, 0, W, H, 0);
        NO_ERROR();
        GLuint fb = 0;
        glGenFramebuffers(1, &fb);
        glBindFramebuffer(GL_FRAMEBUFFER, fb);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, copy, 0);
        read_all(got);
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) expect_pixel(got, x, y, (pattern(x, y) & keep[k]) | fill[k], __LINE__);
        glBindFramebuffer(GL_FRAMEBUFFER, src);
    }
    texture_of(GL_TEXTURE_2D);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB565, 0, 0, W, H, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, 0, 0, W, H, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, 0, 0, W, H, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, 0, 0, W, H, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    // From the integer framebuffer into an unsigned integer format, and its sub-image.
    glBindFramebuffer(GL_FRAMEBUFFER, ints);
    GLuint int_copy = texture_of(GL_TEXTURE_2D);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, 0, 0, W, H, 0);
    NO_ERROR();
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, 2, 2);
    NO_ERROR();
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, int_copy, 0);
    glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_UNSIGNED_INT, words);
    NO_ERROR();
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint32_t want = (x < 2 && y < 2) ? pattern(x + 4, y + 4) : pattern(x, y);
            EXPECT(words[4 * (y * W + x)] == (want & 255) && words[4 * (y * W + x) + 1] == ((want >> 8) & 255));
        }
    // ALPHA (through memory): the pattern's alpha, sampled onto the pbuffer.
    glBindFramebuffer(GL_FRAMEBUFFER, src);
    static uint32_t alphas[W * H];
    for (int i = 0; i < W * H; i++) alphas[i] = (source_texels[i] & 0x00ffffffu) | ((uint32_t)(i & 255) << 24);
    glBindTexture(GL_TEXTURE_2D, src_tex[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, alphas);
    GLuint alpha = texture_of(GL_TEXTURE_2D);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, 0, 0, W, H, 0);
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, W, H);
    program_of("#version 300 es\nin vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0); }\n",
        "#version 300 es\nprecision highp float;\nuniform sampler2D t;\nout vec4 o;\nvoid main() { o = texelFetch(t, ivec2(gl_FragCoord.xy), 0); }\n");
    glBindTexture(GL_TEXTURE_2D, alpha);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    read_all(got);
    for (int i = 0; i < W * H; i++) expect_pixel(got, i % W, i / W, rgba(0, 0, 0, (unsigned)(i & 255)), __LINE__);

    // glInvalidateFramebuffer: a pass after it draws; an upload after it, and another pass, undo it.
    GLuint inv_tex[1];
    GLuint inv = framebuffer_of(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, NULL, inv_tex, 1);
    GLuint red = program_of("#version 300 es\nin vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0); }\n",
        "#version 300 es\nprecision highp float;\nout vec4 o;\nvoid main() { o = vec4(1.0, 0.0, 0.0, 1.0); }\n");
    (void)red;
    const GLenum color0[1] = {GL_COLOR_ATTACHMENT0};
    clear_to(inv, rgba(0, 255, 0, 255));
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, color0);
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, inv);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    read_all(got);
    for (int i = 0; i < W * H; i++) expect_pixel(got, i % W, i / W, rgba(255, 0, 0, 255), __LINE__);
    // Invalidated, then a whole upload of blue: a scissored draw keeps the upload around it.
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, color0);
    static uint32_t blue[W * H];
    for (int i = 0; i < W * H; i++) blue[i] = rgba(0, 0, 255, 255);
    glBindTexture(GL_TEXTURE_2D, inv_tex[0]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, blue);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 4, 4);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_SCISSOR_TEST);
    read_all(got);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) expect_pixel(got, x, y, (x < 4 && y < 4) ? rgba(255, 0, 0, 255) : rgba(0, 0, 255, 255), __LINE__);
    // Invalidated, then a pass elsewhere drawing: the next pass here loads again.
    clear_to(inv, rgba(0, 255, 0, 255));
    glBindFramebuffer(GL_FRAMEBUFFER, inv);
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, color0);
    clear_to(dst, gray);
    glBindFramebuffer(GL_FRAMEBUFFER, inv);
    const GLfloat white[4] = {1, 1, 1, 1};
    glEnable(GL_SCISSOR_TEST);
    glClearBufferfv(GL_COLOR, 0, white);
    glDisable(GL_SCISSOR_TEST);
    read_all(got);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) expect_pixel(got, x, y, (x < 4 && y < 4) ? rgba(255, 255, 255, 255) : rgba(0, 255, 0, 255), __LINE__);
    // The errors; the default framebuffer's names; a part of the framebuffer.
    const GLenum wrong[1] = {GL_BACK};
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, wrong);
    ERROR_IS(GL_INVALID_ENUM);
    const GLenum past[1] = {GL_COLOR_ATTACHMENT0 + 8};
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, past);
    ERROR_IS(GL_INVALID_OPERATION);
    glInvalidateFramebuffer(GL_FRAMEBUFFER, -1, color0);
    ERROR_IS(GL_INVALID_VALUE);
    glInvalidateSubFramebuffer(GL_FRAMEBUFFER, 1, color0, 0, 0, -1, 4);
    ERROR_IS(GL_INVALID_VALUE);
    glInvalidateSubFramebuffer(GL_FRAMEBUFFER, 1, color0, 0, 0, 4, 4);
    glInvalidateFramebuffer(GL_TEXTURE_2D, 1, color0);
    ERROR_IS(GL_INVALID_ENUM);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    const GLenum window[3] = {GL_COLOR, GL_DEPTH, GL_STENCIL};
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 3, window);
    NO_ERROR();
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, color0);
    ERROR_IS(GL_INVALID_ENUM);
}

static void core_phase(void) {
    setup_quad();
    // Depth and stencil: both blitted, then depth alone.
    GLuint rb[4], fb[2];
    glGenRenderbuffers(4, rb);
    glGenFramebuffers(2, fb);
    for (int k = 0; k < 2; k++) {
        glBindRenderbuffer(GL_RENDERBUFFER, rb[2 * k]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
        glBindRenderbuffer(GL_RENDERBUFFER, rb[2 * k + 1]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H);
        glBindFramebuffer(GL_FRAMEBUFFER, fb[k]);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[2 * k]);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rb[2 * k + 1]);
        EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        glClearBufferfi(GL_DEPTH_STENCIL, 0, k == 0 ? 0.25f : 1.0f, k == 0 ? 7 : 0);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb[0]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb[1]);
    glBlitFramebuffer(2, 2, 6, 6, 2, 2, 6, 6, GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    glBlitFramebuffer(8, 8, 12, 12, 8, 8, 12, 12, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb[1]);
    static float depths[W * H];
    glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    uint8_t stencils[W * H];
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, 0x1901, GL_UNSIGNED_BYTE, stencils);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    NO_ERROR();
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int both = x >= 2 && x < 6 && y >= 2 && y < 6, alone = x >= 8 && x < 12 && y >= 8 && y < 12;
            EXPECT(depths[y * W + x] == ((both || alone) ? 0.25f : 1.0f));
            if (stencils[y * W + x] != (both ? 7 : 0)) { fprintf(stderr, "stencil (%d, %d): %u\n", x, y, stencils[y * W + x]); exit(1); }
        }
    // Drawn depth and stencil blits. The source's lower left 4 by 4 box holds 0.5 and 3, the rest 0.25 and 7: scaled
    // twice (both aspects) it fills (0, 0)-(8, 8); mirrored in x (depth alone) from (0, 0)-(8, 8) onto (16, 8)-(8, 16), the
    // box lands at (12, 8)-(16, 12); a 4-sample source cleared to 0.75 and 5 resolves onto (0, 8)-(8, 16) (refused on host
    // Vulkan).
    const char *target = getenv("TEZHIP_GL_TARGET");
    const int metal = !(target && strcmp(target, "vulkan") == 0);
    glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 4, 4);
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.5f, 3);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 1.0f, 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb[0]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb[1]);
    glBlitFramebuffer(0, 0, 4, 4, 0, 0, 8, 8, GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    glBlitFramebuffer(0, 0, 8, 8, 16, 8, 8, 16, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    GLuint ms_rb = 0, ms_fb = 0;
    glGenRenderbuffers(1, &ms_rb);
    glBindRenderbuffer(GL_RENDERBUFFER, ms_rb);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_DEPTH24_STENCIL8, W, H);
    glGenFramebuffers(1, &ms_fb);
    glBindFramebuffer(GL_FRAMEBUFFER, ms_fb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, ms_rb);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.75f, 5);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, ms_fb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb[1]);
    glBlitFramebuffer(0, 0, 8, 8, 0, 0, 4, 4, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    ERROR_IS(GL_INVALID_OPERATION);
    glBlitFramebuffer(0, 8, 8, 16, 0, 8, 8, 16, GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    if (metal) NO_ERROR(); else ERROR_IS(GL_INVALID_OPERATION);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb[1]);
    glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, 0x1901, GL_UNSIGNED_BYTE, stencils);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    NO_ERROR();
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float depth = 1.0f;
            unsigned stencil = 0;
            if (x < 8 && y < 8) { depth = 0.5f; stencil = 3; }
            else if (x >= 12 && y >= 8 && y < 12) depth = 0.5f;
            else if (x >= 8 && y >= 8) depth = 0.25f;
            else if (x < 8 && y >= 8 && metal) { depth = 0.75f; stencil = 5; }
            if (depths[y * W + x] != depth || stencils[y * W + x] != stencil) {
                fprintf(stderr, "drawn depth blit (%d, %d): %g, %u (want %g, %u)\n", x, y, depths[y * W + x], stencils[y * W + x], depth, stencil);
                exit(1);
            }
        }

    // Core's depth copies: fb[0]'s depth and stencil (0.25 and 7, its lower left 4 by 4 box 0.5 and 3) copied into a
    // DEPTH24_STENCIL8 texture and read back by glGetTexImage, then a 2 by 2 sub-image copied over the box's corner; into
    // DEPTH_COMPONENT16, converted (refused on host Vulkan, whose blits take one depth format).
    typedef void (*GetTexImage)(GLenum, GLint, GLenum, GLenum, void *);
    GetTexImage get_tex_image = (GetTexImage)eglGetProcAddress("glGetTexImage");
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb[0]);
    GLuint depth_texture = texture_of(GL_TEXTURE_2D);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, 0, 0, 8, 8, 0);
    NO_ERROR();
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 2, 2, 6, 6, 2, 2);
    NO_ERROR();
    uint32_t words[8 * 8];
    get_tex_image(GL_TEXTURE_2D, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, words);
    NO_ERROR();
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            const int box = x < 4 && y < 4 && !(x >= 2 && y >= 2);
            const uint32_t want = box ? ((8388608u << 8) | 3u) : ((4194304u << 8) | 7u);
            if (words[y * 8 + x] != want) { fprintf(stderr, "depth copy (%d, %d): %08x, want %08x\n", x, y, words[y * 8 + x], want); exit(1); }
        }
    GLuint narrow_depth = texture_of(GL_TEXTURE_2D);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, 0, 0, 8, 8, 0);
    if (metal) {
        NO_ERROR();
        uint16_t shorts[8 * 8];
        get_tex_image(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, shorts);
        NO_ERROR();
        for (int i = 0; i < 64; i++) EXPECT(shorts[i] == ((i % 8) < 4 && i / 8 < 4 ? 32768 : 16384));
    } else {
        ERROR_IS(GL_INVALID_OPERATION);
    }
    glDeleteTextures(1, &narrow_depth);
    glDeleteTextures(1, &depth_texture);

    // Half floats into bytes (clamped), and bytes into half floats.
    GLuint textures[3];
    GLuint halves = 0, bytes = 0, back = 0;
    glGenFramebuffers(1, &halves);
    glGenFramebuffers(1, &bytes);
    glGenFramebuffers(1, &back);
    const GLenum formats[3] = {GL_RGBA16F, GL_RGBA8, GL_RGBA16F};
    const GLuint fbs[3] = {halves, bytes, back};
    for (int k = 0; k < 3; k++) {
        textures[k] = texture_of(GL_TEXTURE_2D);
        glTexStorage2D(GL_TEXTURE_2D, 1, formats[k], W, H);
        glBindFramebuffer(GL_FRAMEBUFFER, fbs[k]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[k], 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, halves);
    const GLfloat wide[4] = {0.502f, 3.0f, -1.0f, 1.0f};
    glClearBufferfv(GL_COLOR, 0, wide);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, halves);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, bytes);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, bytes);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, back);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    uint32_t got[W * H];
    glBindFramebuffer(GL_READ_FRAMEBUFFER, bytes);
    read_all(got);
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(128, 255, 0, 255));
    static float floats[W * H * 4];
    glBindFramebuffer(GL_READ_FRAMEBUFFER, back);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, floats);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(floats[4 * i] > 0.5f && floats[4 * i] < 0.51f && floats[4 * i + 1] == 1.0f && floats[4 * i + 2] == 0.0f);

    // An sRGB source as it is stored, and decoded with GL_FRAMEBUFFER_SRGB (GL 4.4, 18.3.1): sRGB 188 is linear 0.5 (to within a step).
    GLuint srgb = texture_of(GL_TEXTURE_2D);
    static uint32_t encoded[W * H];
    for (int i = 0; i < W * H; i++) encoded[i] = rgba(188, 255, 0, 255);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, encoded);
    GLuint srgb_fb = 0;
    glGenFramebuffers(1, &srgb_fb);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, srgb_fb);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, srgb, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, bytes);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, bytes);
    read_all(got);
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == encoded[i]);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, srgb_fb);
    glEnable(0x8DB9);                           // GL_FRAMEBUFFER_SRGB
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glDisable(0x8DB9);
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, bytes);
    read_all(got);
    for (int i = 0; i < W * H; i++) EXPECT((got[i] & 255) >= 127 && (got[i] & 255) <= 129 && ((got[i] >> 8) & 255) == 255);

    // A 3D texture's slice 1 blitted into, slices 0 and 2 kept.
    GLuint volume = texture_of(GL_TEXTURE_3D);
    static uint32_t slices[W * H * 3];
    for (int i = 0; i < W * H * 3; i++) slices[i] = rgba(1, 2, 3, 4);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, W, H, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, slices);
    GLuint slice_fb = 0;
    glGenFramebuffers(1, &slice_fb);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, slice_fb);
    glFramebufferTextureLayer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, volume, 0, 1);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    NO_ERROR();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, slice_fb);
    read_all(got);
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(128, 255, 0, 255));
    glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, volume, 0, 2);
    read_all(got);
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(1, 2, 3, 4));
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
    puts("gl_blits: ok");
    return 0;
}
