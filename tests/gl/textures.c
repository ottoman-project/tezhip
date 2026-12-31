// Tezhip's GL ES 2.0 textures: uploads of every RGB and RGBA format and
// type, read back through framebuffer attachments (the unpack alignment, RGB's alpha 1, the packed
// types widened as GL rounds); glTexSubImage2D ordered with clears; mip levels (level 0 kept as the image
// grows a chain, a level 0 respecified); cube faces; parameters; names, units and the default texture;
// errors; textures shared between contexts.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

// An n-bit value widened to 8 bits as GL converts it: round(v * 255 / (2^n - 1)).
static unsigned widen(unsigned v, unsigned bits) {
    unsigned most = (1u << bits) - 1;
    return (v * 255 + most / 2) / most;
}

static GLuint fb;

// Reads the w by h framebuffer into `out`, checking for errors.
#define read_into(...) read_into_at(__LINE__, __VA_ARGS__)
static void read_into_at(int line, int w, int h, uint32_t *out) {
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    memset(out, 0xcd, (size_t)w * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, error); exit(1); }
}

static void expect_texels(int line, int w, int h, const uint32_t *expected) {
    uint32_t got[64];
    read_into_at(line, w, h, got);
    for (int i = 0; i < w * h; i++)
        if (got[i] != expected[i]) {
            fprintf(stderr, "line %d: texel %d (%d, %d): %08x, expected %08x\n", line, i, i % w, i / w, got[i], expected[i]);
            exit(1);
        }
}

static void attach(GLenum target, GLuint texture) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, texture, 0);
    EXPECT(glGetError() == GL_NO_ERROR);
}

int main(void) {
    EGLDisplay display = eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, NULL, EGL_NO_CONTEXT, es2);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
    GLint value = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &value);
    EXPECT(value >= 2048);
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &value);
    EXPECT(value >= 8);
    // ETC1 alone, where the target offers it (tests/gl/sampling.c draws it).
    glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &value);
    EXPECT(value == (strstr((const char *)glGetString(GL_EXTENSIONS), "GL_OES_compressed_ETC1_RGB8_texture") != NULL ? 1 : 0));
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    GLuint tex[8];
    glGenTextures(8, tex);
    EXPECT(!glIsTexture(tex[0]));
    uint32_t expected[64];

    // RGBA bytes, 3 by 2.
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    EXPECT(glIsTexture(tex[0]));
    const uint32_t rgba_texels[6] = {rgba(1, 2, 3, 4), rgba(5, 6, 7, 8), rgba(9, 10, 11, 12), rgba(13, 14, 15, 16), rgba(17, 18, 19, 20),
        rgba(21, 22, 23, 24)};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 3, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba_texels);
    attach(GL_TEXTURE_2D, tex[0]);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &value);
    EXPECT(value == GL_TEXTURE);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &value);
    EXPECT(value == (GLint)tex[0]);
    expect_texels(__LINE__, 3, 2, rgba_texels);

    // RGB bytes, 5 by 2: rows 15 bytes, padded to 16 at the default unpack alignment, packed at 1. Alpha
    // reads 1.
    uint8_t rgb[2 * 16];
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 16; x++) rgb[y * 16 + x] = (uint8_t)(40 + y * 16 + x);
    glBindTexture(GL_TEXTURE_2D, tex[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 5, 2, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    attach(GL_TEXTURE_2D, tex[1]);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 5; x++) {
            const uint8_t *p = rgb + y * 16 + 3 * x;
            expected[y * 5 + x] = rgba(p[0], p[1], p[2], 255);
        }
    expect_texels(__LINE__, 5, 2, expected);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 5, 2, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    for (int i = 0; i < 10; i++) expected[i] = rgba(rgb[3 * i], rgb[3 * i + 1], rgb[3 * i + 2], 255);
    expect_texels(__LINE__, 5, 2, expected);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    // Defined without texels: alpha still reads 1.
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 2, 2, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
    uint32_t got[64];
    read_into(2, 2, got);
    for (int i = 0; i < 4; i++) EXPECT(got[i] >> 24 == 255);

    // The packed types, widened as GL rounds.
    const uint16_t p565[2] = {0xf81f, 0x07e0 | 0x0005};
    glBindTexture(GL_TEXTURE_2D, tex[2]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 2, 1, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, p565);
    attach(GL_TEXTURE_2D, tex[2]);
    for (int i = 0; i < 2; i++)
        expected[i] = rgba(widen(p565[i] >> 11, 5), widen((p565[i] >> 5) & 63, 6), widen(p565[i] & 31, 5), 255);
    expect_texels(__LINE__, 2, 1, expected);
    const uint16_t p4444[2] = {0x1234, 0xfa50};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 1, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, p4444);
    for (int i = 0; i < 2; i++)
        expected[i] = rgba(widen(p4444[i] >> 12, 4), widen((p4444[i] >> 8) & 15, 4), widen((p4444[i] >> 4) & 15, 4), widen(p4444[i] & 15, 4));
    expect_texels(__LINE__, 2, 1, expected);
    const uint16_t p5551[2] = {0x8421, 0x7bde};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 1, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, p5551);
    for (int i = 0; i < 2; i++)
        expected[i] = rgba(widen(p5551[i] >> 11, 5), widen((p5551[i] >> 6) & 31, 5), widen((p5551[i] >> 1) & 31, 5), (p5551[i] & 1) ? 255 : 0);
    expect_texels(__LINE__, 2, 1, expected);

    // glTexSubImage2D after a clear of the texture: both, in order; a packed type into an RGBA level.
    glBindTexture(GL_TEXTURE_2D, tex[3]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    attach(GL_TEXTURE_2D, tex[3]);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    const uint32_t patch[2] = {rgba(0, 0, 255, 255), rgba(0, 255, 0, 255)};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 1, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, patch);
    const uint16_t white4444 = 0xffff;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 3, 2, 1, 1, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, &white4444);
    EXPECT(glGetError() == GL_NO_ERROR);
    for (int i = 0; i < 12; i++) expected[i] = rgba(255, 0, 0, 255);
    expected[1 * 4 + 1] = patch[0];
    expected[1 * 4 + 2] = patch[1];
    expected[2 * 4 + 3] = rgba(255, 255, 255, 255);
    expect_texels(__LINE__, 4, 3, expected);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 3, 2, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, patch);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGB, GL_UNSIGNED_BYTE, patch);
    EXPECT(glGetError() == GL_INVALID_OPERATION);   // RGB into an RGBA level
    glTexSubImage2D(GL_TEXTURE_2D, 1, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, patch);
    EXPECT(glGetError() == GL_INVALID_OPERATION);   // level 1 undefined

    // Mip levels: level 0 first, then 1 and 2 (the image grows a chain; level 0 comes across); level 0
    // respecified at a new size, then back (the levels it left wait staged).
    glBindTexture(GL_TEXTURE_2D, tex[4]);
    uint32_t level0[16];
    for (int i = 0; i < 16; i++) level0[i] = rgba((unsigned)i * 10, 255 - (unsigned)i, 7, 255);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, level0);
    const uint32_t level1[4] = {rgba(1, 1, 1, 1), rgba(2, 2, 2, 2), rgba(3, 3, 3, 3), rgba(4, 4, 4, 4)};
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, level1);
    glTexImage2D(GL_TEXTURE_2D, 2, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, level1);
    attach(GL_TEXTURE_2D, tex[4]);
    expect_texels(__LINE__, 4, 4, level0);
    const uint32_t small[4] = {rgba(9, 8, 7, 6), rgba(5, 4, 3, 2), rgba(1, 0, 1, 0), rgba(2, 3, 4, 5)};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, small);
    expect_texels(__LINE__, 2, 2, small);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, level0);
    expect_texels(__LINE__, 4, 4, level0);
    // A level inconsistent with level 0 is taken (and waits); level 0 is unaffected.
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA, 3, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(glGetError() == GL_NO_ERROR);
    expect_texels(__LINE__, 4, 4, level0);
    // Rendered into, then a higher level defined: the rendered texels come across.
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, level1);
    for (int i = 0; i < 16; i++) expected[i] = rgba(0, 0, 255, 255);
    expect_texels(__LINE__, 4, 4, expected);

    // A cube map: each face its own color, each read through its own attachment.
    glBindTexture(GL_TEXTURE_CUBE_MAP, tex[5]);
    for (int f = 0; f < 6; f++) {
        uint32_t face[4];
        for (int i = 0; i < 4; i++) face[i] = rgba(10u * (unsigned)f, (unsigned)i, 200, 255);
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, face);
    }
    EXPECT(glGetError() == GL_NO_ERROR);
    for (int f = 5; f >= 0; f--) {
        attach(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, tex[5]);
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_CUBE_MAP_FACE, &value);
        EXPECT(value == (GLint)(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f));
        for (int i = 0; i < 4; i++) expected[i] = rgba(10u * (unsigned)f, (unsigned)i, 200, 255);
        expect_texels(__LINE__, 2, 2, expected);
    }
    // Rendering to one face (a clear through its attachment) leaves the others as they were.
    attach(GL_TEXTURE_CUBE_MAP_POSITIVE_Z, tex[5]);
    glClearColor(1, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    for (int f = 0; f < 6; f++) {
        attach(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, tex[5]);
        for (int i = 0; i < 4; i++) expected[i] = f == 4 ? rgba(255, 255, 0, 255) : rgba(10u * (unsigned)f, (unsigned)i, 200, 255);
        expect_texels(__LINE__, 2, 2, expected);
    }
    glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_Y, 0, GL_RGBA, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(glGetError() == GL_INVALID_VALUE);       // faces are square
    glBindTexture(GL_TEXTURE_2D, tex[5]);
    EXPECT(glGetError() == GL_INVALID_OPERATION);   // a cube from its first binding
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[5], 0);
    EXPECT(glGetError() == GL_INVALID_OPERATION);

    glBindTexture(GL_TEXTURE_2D, tex[6]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(glGetError() == GL_INVALID_OPERATION);   // internal format and format differ
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1, 1, 0, GL_RGB, GL_UNSIGNED_SHORT_4_4_4_4, NULL);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(glGetError() == GL_INVALID_VALUE);       // border
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_FLOAT, NULL);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glTexImage2D(GL_TEXTURE_2D, 0, 0x1234, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &value);
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA, value, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glTexImage2D(0x1234, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    // A compressed format Tezhip does not offer (S3TC's DXT1; ETC1 is tests/gl/sampling.c's).
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x83f0, 4, 4, 0, 8, rgb);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[0], 1);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    GLint units = 0;
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &units);
    glActiveTexture(GL_TEXTURE0 + (GLenum)units);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    // LUMINANCE is not color-renderable.
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, 2, 2, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, rgb);
    EXPECT(glGetError() == GL_NO_ERROR);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[6], 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE_ALPHA, 2, 2, 0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, rgb);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, 2, 2, 0, GL_ALPHA, GL_UNSIGNED_BYTE, rgb);
    EXPECT(glGetError() == GL_NO_ERROR);

    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &value);
    EXPECT(value == GL_NEAREST_MIPMAP_LINEAR);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &value);
    EXPECT(value == GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLfloat)GL_CLAMP_TO_EDGE);
    GLfloat f = 0;
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &f);
    EXPECT(f == (GLfloat)GL_CLAMP_TO_EDGE);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &value);
    EXPECT(value == GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glTexParameteri(GL_TEXTURE_2D, 0x1234, GL_LINEAR);
    EXPECT(glGetError() == GL_INVALID_ENUM);

    // Units and the default texture (name 0), which takes texels too.
    glActiveTexture(GL_TEXTURE3);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &value);
    EXPECT(value == GL_TEXTURE3);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &value);
    EXPECT(value == 0);
    glBindTexture(GL_TEXTURE_2D, tex[7]);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &value);
    EXPECT(value == (GLint)tex[7]);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &value);
    EXPECT(value == (GLint)tex[6]);
    glBindTexture(GL_TEXTURE_2D, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba_texels);
    EXPECT(glGetError() == GL_NO_ERROR && !glIsTexture(0));
    // Deleted while bound (unit 3) and attached (the bound framebuffer): unit 3 takes the default, and the
    // framebuffer lets it go.
    attach(GL_TEXTURE_2D, tex[0]);
    glDeleteTextures(1, &tex[0]);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
    glDeleteTextures(1, &tex[7]);
    glActiveTexture(GL_TEXTURE3);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &value);
    EXPECT(value == 0);
    glActiveTexture(GL_TEXTURE0);

    // Shared with a context made sharing this one; another context does not see it.
    EGLContext sharing = eglCreateContext(display, NULL, context, es2);
    EXPECT(sharing != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, sharing));
    EXPECT(glIsTexture(tex[4]));
    GLuint theirs = 0;
    glGenFramebuffers(1, &theirs);
    glBindFramebuffer(GL_FRAMEBUFFER, theirs);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[4], 0);
    for (int i = 0; i < 16; i++) expected[i] = rgba(0, 0, 255, 255);
    expect_texels(__LINE__, 4, 4, expected);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, sharing) && eglDestroyContext(display, context) && eglTerminate(display));
    printf("gl textures: ok\n");
    return 0;
}
