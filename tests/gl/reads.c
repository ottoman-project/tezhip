// Tezhip's reads of ES 3.0 and GL 3.3 core, every value checked against values computed
// here. In an ES 3.0 context: glReadPixels of an R8 buffer (RGBA bytes and its implementation
// read format, RED bytes), unsigned and signed integer buffers (RGBA_INTEGER of their 32-bit types, and of their own),
// RGB10_A2 (bytes and its packing), RGB565 (its packing); the pack state's row length, skipped rows and pixels and
// alignment, with the bytes around untouched; a read past the framebuffer's edge; a pixel pack buffer at an offset, and
// its errors; the read buffer GL_NONE. In a 3.3 core context: a half-float buffer read as floats and as clamped bytes,
// BGRA in reversed 8-8-8-8 words, depth and stencil reads of a depth-stencil renderbuffer (floats, shorts, stencil bytes,
// 24-8 words), and glGetTexImage of a 2D level (bytes and floats), a mip level, a 3D level's slices, a level waiting
// staged, a depth texture, an integer texture and a 1D array's layers, with its errors.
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
#define W 8
#define H 8

// Desktop GL's (GL/glcorearb.h's; this test includes ES 3.0's header alone).
#define GL_BGRA_ 0x80E1
#define GL_UNSIGNED_INT_8_8_8_8_REV_ 0x8367
#define GL_STENCIL_INDEX_ 0x1901
#define GL_TEXTURE_1D_ARRAY_ 0x8C18
#define GL_PACK_IMAGE_HEIGHT_ 0x806C
typedef void (*GetTexImage)(GLenum, GLint, GLenum, GLenum, void *);

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

static GLuint framebuffer_of(GLenum internal) {
    GLuint rb = 0, fb = 0;
    glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glRenderbufferStorage(GL_RENDERBUFFER, internal, W, H);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    NO_ERROR();
    return fb;
}

static void implementation_read(GLenum format, GLenum type, int line) {
    GLint f = 0, t = 0;
    glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &f);
    glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &t);
    if ((GLenum)f != format || (GLenum)t != type) { fprintf(stderr, "line %d: read format 0x%x 0x%x, expected 0x%x 0x%x\n", line, f, t, format, type); exit(1); }
}

static GLuint texture_of(GLenum target) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(target, t);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

static void es3_phase(void) {
    // R8: RGBA bytes read (0, 0, 1) beside red; its implementation format RED bytes.
    framebuffer_of(GL_R8);
    const GLfloat half_red[4] = {0.6f, 0.2f, 0.3f, 0.4f};
    glClearBufferfv(GL_COLOR, 0, half_red);
    uint32_t pixels[W * H];
    memset(pixels, 0, sizeof pixels);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(pixels[i] == rgba(153, 0, 0, 255));
    implementation_read(GL_RED, GL_UNSIGNED_BYTE, __LINE__);
    uint8_t reds[W * H];
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, GL_RED, GL_UNSIGNED_BYTE, reds);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(reds[i] == 153);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, pixels);
    ERROR_IS(GL_INVALID_OPERATION);
    glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_UNSIGNED_INT, pixels);
    ERROR_IS(GL_INVALID_OPERATION);

    // Unsigned and signed integer buffers.
    framebuffer_of(GL_RGBA8UI);
    const GLuint unsigned_values[4] = {200, 7, 9, 1};
    glClearBufferuiv(GL_COLOR, 0, unsigned_values);
    static uint32_t words[W * H * 4];
    glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_UNSIGNED_INT, words);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(words[4 * i] == 200 && words[4 * i + 1] == 7 && words[4 * i + 2] == 9 && words[4 * i + 3] == 1);
    implementation_read(GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, __LINE__);
    glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(pixels[i] == rgba(200, 7, 9, 1));
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    ERROR_IS(GL_INVALID_OPERATION);
    glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_INT, words);
    ERROR_IS(GL_INVALID_OPERATION);
    framebuffer_of(GL_RGBA8I);
    const GLint signed_values[4] = {-5, 100, -128, 127};
    glClearBufferiv(GL_COLOR, 0, signed_values);
    glReadPixels(0, 0, W, H, GL_RGBA_INTEGER, GL_INT, words);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT((int32_t)words[4 * i] == -5 && words[4 * i + 1] == 100 && (int32_t)words[4 * i + 2] == -128 && words[4 * i + 3] == 127);

    // RGB10_A2: bytes, and its own packing.
    framebuffer_of(GL_RGB10_A2);
    const GLfloat ten[4] = {1.0f, 0.0f, 1.0f, 1.0f / 3.0f};
    glClearBufferfv(GL_COLOR, 0, ten);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, words);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(words[i] == (1023u | (1023u << 20) | (1u << 30)));
    implementation_read(GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, __LINE__);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(pixels[i] == rgba(255, 0, 255, 85));

    // RGB565: its packing.
    framebuffer_of(GL_RGB565);
    const GLfloat cyan[4] = {0, 1, 1, 1};
    glClearBufferfv(GL_COLOR, 0, cyan);
    implementation_read(GL_RGB, GL_UNSIGNED_SHORT_5_6_5, __LINE__);
    uint16_t shorts[W * H];
    glReadPixels(0, 0, W, H, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, shorts);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(shorts[i] == 0x07ff);

    // The pack state: a 3x2 read at (1, 2) into rows 6 pixels long, a row and 2 pixels skipped; the bytes around kept.
    framebuffer_of(GL_RGBA8);
    glEnable(GL_SCISSOR_TEST);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            glScissor(x, y, 1, 1);
            const GLfloat c[4] = {(GLfloat)x / 255.0f, (GLfloat)y / 255.0f, 0.502f, 1.0f};
            glClearBufferfv(GL_COLOR, 0, c);
        }
    glDisable(GL_SCISSOR_TEST);
    uint32_t packed[6 * 4];
    for (int i = 0; i < 24; i++) packed[i] = 0xdeadbeefu;
    glPixelStorei(GL_PACK_ROW_LENGTH, 6);
    glPixelStorei(GL_PACK_SKIP_ROWS, 1);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 2);
    glReadPixels(1, 2, 3, 2, GL_RGBA, GL_UNSIGNED_BYTE, packed);
    NO_ERROR();
    for (int row = 0; row < 4; row++)
        for (int k = 0; k < 6; k++) {
            int inside = row >= 1 && row < 3 && k >= 2 && k < 5;
            uint32_t want = inside ? rgba((unsigned)(1 + k - 2), (unsigned)(2 + row - 1), 128, 255) : 0xdeadbeefu;
            if (packed[row * 6 + k] != want) { fprintf(stderr, "packed (%d, %d): %08x, expected %08x\n", k, row, packed[row * 6 + k], want); exit(1); }
        }
    GLint value = 0;
    glGetIntegerv(GL_PACK_ROW_LENGTH, &value);
    EXPECT(value == 6);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, -1);
    ERROR_IS(GL_INVALID_VALUE);

    // A read past the edge: only the framebuffer's pixels written.
    uint32_t edge[4] = {1, 2, 3, 4};
    glReadPixels(W - 2, 0, 4, 1, GL_RGBA, GL_UNSIGNED_BYTE, edge);
    NO_ERROR();
    EXPECT(edge[0] == rgba(W - 2, 0, 128, 255) && edge[1] == rgba(W - 1, 0, 128, 255) && edge[2] == 3 && edge[3] == 4);

    // A pixel pack buffer: the read at an offset; then reads past its end, and a misaligned offset for words.
    GLuint pack = 0;
    glGenBuffers(1, &pack);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pack);
    glBufferData(GL_PIXEL_PACK_BUFFER, 16 + W * H * 4, NULL, GL_STREAM_READ);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, (void *)16);
    NO_ERROR();
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &value);
    EXPECT((GLuint)value == pack);
    const uint32_t *mapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 16, W * H * 4, GL_MAP_READ_BIT);
    EXPECT(mapped != NULL);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) EXPECT(mapped[y * W + x] == rgba((unsigned)x, (unsigned)y, 128, 255));
    glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, (void *)20);
    ERROR_IS(GL_INVALID_OPERATION);
    framebuffer_of(GL_RGBA8UI);
    glReadPixels(0, 0, 1, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, (void *)2);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glDeleteBuffers(1, &pack);

    glReadBuffer(GL_NONE);
    glReadPixels(0, 0, 1, 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, words);
    ERROR_IS(GL_INVALID_OPERATION);
    glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &value);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static float half_to_float(uint16_t h) {
    unsigned e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? (float)m / 1024.0f / 16384.0f : (1.0f + (float)m / 1024.0f) * (e >= 15 ? (float)(1u << (e - 15)) : 1.0f / (float)(1u << (15 - e)));
    return (h & 0x8000) ? -v : v;
}

static void core_phase(void) {
    GetTexImage get_tex_image = (GetTexImage)eglGetProcAddress("glGetTexImage");
    EXPECT(get_tex_image != NULL);

    // A half-float buffer: floats, and bytes clamped.
    framebuffer_of(GL_RGBA16F);
    const GLfloat wide[4] = {0.25f, -2.0f, 1000.0f, 0.5f};
    glClearBufferfv(GL_COLOR, 0, wide);
    static float floats[W * H * 4];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, floats);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(floats[4 * i] == 0.25f && floats[4 * i + 1] == -2.0f && floats[4 * i + 2] == 1000.0f && floats[4 * i + 3] == 0.5f);
    uint32_t pixels[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(pixels[i] == rgba(64, 0, 255, 128));
    uint16_t halves[W * H * 2];
    glReadPixels(0, 0, W, H, GL_RG, GL_HALF_FLOAT, halves);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(half_to_float(halves[2 * i]) == 0.25f && half_to_float(halves[2 * i + 1]) == -2.0f);
    // GL_CLAMP_READ_COLOR: GL_TRUE clamps float buffers' reads too.
    typedef void (*ClampColor)(GLenum, GLenum);
    ClampColor clamp_color = (ClampColor)eglGetProcAddress("glClampColor");
    clamp_color(0x891C, GL_TRUE);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, floats);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(floats[4 * i] == 0.25f && floats[4 * i + 1] == 0.0f && floats[4 * i + 2] == 1.0f && floats[4 * i + 3] == 0.5f);
    // A signed normalized buffer at -0.5: read as 0 by default (GL_FIXED_ONLY clamps fixed-point buffers), as -64 / 127
    // (or -63 / 127: -63.5 rounds either way) once clamping is off.
    clamp_color(0x891C, 0x891D);
    framebuffer_of(GL_R8_SNORM);
    const GLfloat negative[4] = {-0.5f, 0.0f, 0.0f, 1.0f};
    glClearBufferfv(GL_COLOR, 0, negative);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, floats);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(floats[4 * i] == 0.0f);
    clamp_color(0x891C, GL_FALSE);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, floats);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(floats[4 * i] == -64.0f / 127.0f || floats[4 * i] == -63.0f / 127.0f);
    clamp_color(0x891C, 0x891D);

    // BGRA in reversed 8-8-8-8 words.
    framebuffer_of(GL_RGBA8);
    const GLfloat color[4] = {0.2f, 0.4f, 0.6f, 0.8f};
    glClearBufferfv(GL_COLOR, 0, color);
    glReadPixels(0, 0, W, H, GL_BGRA_, GL_UNSIGNED_INT_8_8_8_8_REV_, pixels);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(pixels[i] == ((204u << 24) | (51u << 16) | (102u << 8) | 153u));
    glReadPixels(0, 0, W, H, GL_RGB, GL_UNSIGNED_INT_8_8_8_8_REV_, pixels);
    ERROR_IS(GL_INVALID_OPERATION);
    glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, floats);
    ERROR_IS(GL_INVALID_OPERATION);

    // Depth and stencil of a depth-stencil renderbuffer.
    GLuint ds = 0;
    glGenRenderbuffers(1, &ds);
    glBindRenderbuffer(GL_RENDERBUFFER, ds);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, ds);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.25f, 0x5a);
    glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, floats);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(floats[i] == 0.25f);
    uint16_t depths[W * H];
    glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, depths);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(depths[i] == 16384);
    uint8_t stencils[W * H];
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, W, H, GL_STENCIL_INDEX_, GL_UNSIGNED_BYTE, stencils);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) if (stencils[i] != 0x5a) { fprintf(stderr, "stencil %d: %u\n", i, stencils[i]); exit(1); }
    glReadPixels(0, 0, W, H, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, pixels);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(pixels[i] == ((4194304u << 8) | 0x5au));
    // A type other than DEPTH_STENCIL's: GL_INVALID_ENUM (as KHR-GL33 checks).
    glReadPixels(0, 0, W, H, GL_DEPTH_STENCIL, GL_FLOAT, floats);
    ERROR_IS(GL_INVALID_ENUM);
    // Depths 1.0 and 0.6 as 24-bit words: 0xffffff and round(0.6 * 0xffffff), the scale 2^24 - 1 (f32 rounding gave
    // 1.0 as 2^24, wrapping to 0, and 0.6 one too high).
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 1.0f, 1);
    glReadPixels(0, 0, W, H, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, pixels);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(pixels[i] == 0xffffff01u);
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.6f, 2);
    glReadPixels(0, 0, W, H, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, pixels);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(pixels[i] == ((10066329u << 8) | 2u));
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // glGetTexImage: a 2D level as bytes and floats, and its mip level 1.
    uint32_t texels[W * H];
    for (int i = 0; i < W * H; i++) texels[i] = rgba((unsigned)(i * 3), (unsigned)(255 - i), (unsigned)(i & 7) * 30, 255 - (unsigned)i);
    texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    uint32_t small[4 * 4];
    for (int i = 0; i < 16; i++) small[i] = rgba(9, 8, 7, (unsigned)i);
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W / 2, H / 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, small);
    memset(pixels, 0, sizeof pixels);
    get_tex_image(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    EXPECT(memcmp(pixels, texels, sizeof texels) == 0);
    get_tex_image(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, floats);
    NO_ERROR();
    for (int i = 0; i < W * H; i++) EXPECT(floats[4 * i] == (float)(i * 3) / 255.0f && floats[4 * i + 3] == (float)(255 - i) / 255.0f);
    get_tex_image(GL_TEXTURE_2D, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    EXPECT(memcmp(pixels, small, sizeof small) == 0);
    // A level waiting staged (its size fits no chain of the image's).
    uint32_t odd[3 * 5];
    for (int i = 0; i < 15; i++) odd[i] = rgba(1, 2, 3, (unsigned)(i + 100));
    glTexImage2D(GL_TEXTURE_2D, 3, GL_RGBA8, 3, 5, 0, GL_RGBA, GL_UNSIGNED_BYTE, odd);
    get_tex_image(GL_TEXTURE_2D, 3, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    EXPECT(memcmp(pixels, odd, sizeof odd) == 0);
    get_tex_image(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, pixels);
    ERROR_IS(GL_INVALID_OPERATION);
    get_tex_image(GL_TEXTURE_CUBE_MAP, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    ERROR_IS(GL_INVALID_ENUM);
    get_tex_image(GL_TEXTURE_2D, -1, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    ERROR_IS(GL_INVALID_VALUE);

    // A 3D level's slices, images 5 rows apart (the pack image height).
    texture_of(GL_TEXTURE_3D);
    uint32_t volume[2 * 2 * 3];
    for (int i = 0; i < 12; i++) volume[i] = rgba((unsigned)i, (unsigned)(2 * i), 0, 255);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 2, 2, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, volume);
    glPixelStorei(GL_PACK_IMAGE_HEIGHT_, 5);
    uint32_t images[2 * 5 * 3];
    for (int i = 0; i < 30; i++) images[i] = 0xabababab;
    get_tex_image(GL_TEXTURE_3D, 0, GL_RGBA, GL_UNSIGNED_BYTE, images);
    glPixelStorei(GL_PACK_IMAGE_HEIGHT_, 0);
    NO_ERROR();
    for (int z = 0; z < 3; z++)
        for (int y = 0; y < 5; y++)
            for (int x = 0; x < 2; x++)
                EXPECT(images[z * 10 + y * 2 + x] == (y < 2 ? volume[z * 4 + y * 2 + x] : 0xabababab));

    // A depth texture as floats; an integer texture as integers; a 1D array's layers as rows.
    texture_of(GL_TEXTURE_2D);
    float depth_values[4] = {0.0f, 0.25f, 0.5f, 1.0f};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, 2, 2, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depth_values);
    get_tex_image(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, floats);
    NO_ERROR();
    EXPECT(memcmp(floats, depth_values, sizeof depth_values) == 0);
    get_tex_image(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, floats);
    ERROR_IS(GL_INVALID_OPERATION);
    texture_of(GL_TEXTURE_2D);
    const uint16_t integers[8] = {1, 2, 3, 4, 60000, 6, 7, 8};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16UI, 2, 1, 0, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, integers);
    uint32_t read_ints[8];
    get_tex_image(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, read_ints);
    NO_ERROR();
    for (int i = 0; i < 8; i++) EXPECT(read_ints[i] == integers[i]);
    uint8_t clamped[8];
    get_tex_image(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, clamped);
    NO_ERROR();
    EXPECT(clamped[4] == 255 && clamped[5] == 6);
    texture_of(GL_TEXTURE_1D_ARRAY_);
    uint32_t rows[4 * 3];
    for (int i = 0; i < 12; i++) rows[i] = rgba(5, (unsigned)i, 5, 5);
    glTexImage2D(GL_TEXTURE_1D_ARRAY_, 0, GL_RGBA8, 4, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, rows);
    get_tex_image(GL_TEXTURE_1D_ARRAY_, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    EXPECT(memcmp(pixels, rows, sizeof rows) == 0);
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
    puts("gl_reads: ok");
    return 0;
}
