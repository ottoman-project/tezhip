// Tezhip's desktop textures of GL 3.3 core, in a 3.3 core context,
// every pixel checked against values computed here: 1D textures (texelFetch and texture()), 1D arrays (glTexImage2D's rows
// as layers, a layer replaced), rectangles read at texel coordinates (texture() and texelFetch) with their one level,
// clamping and filters, buffer textures (glTexBuffer) through float and unsigned samplers with the buffer rewritten while
// a draw reads it, a 16-bit normalized format, the bindings and limits, and the errors. Then (the second half) desktop's
// uploads of any client data (BGRA and BGR, the reversed and 8-8-8-8 packings, floats into bytes, a single green, integer
// BGRA, 32-bit integers into 16-bit normalized texels), border colors, the level queries,
// RGTC blocks, and a row of the framebuffer copied into a 1D texture. Then a 1D depth texture, a swizzled depth
// texture, and a signed normalized one rendered into.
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
#define W 16
#define H 16

// Desktop GL's (GL/glcorearb.h's; this test includes ES 3.0's header alone).
#define GL_TEXTURE_1D_ 0x0DE0
#define GL_TEXTURE_1D_ARRAY_ 0x8C18
#define GL_TEXTURE_RECTANGLE_ 0x84F5
#define GL_TEXTURE_BUFFER_ 0x8C2A
#define GL_TEXTURE_BINDING_1D_ 0x8068
#define GL_TEXTURE_BINDING_RECTANGLE_ 0x84F6
#define GL_TEXTURE_BINDING_BUFFER_ 0x8C2C
#define GL_MAX_TEXTURE_BUFFER_SIZE_ 0x8C2B
#define GL_R16_ 0x822A
typedef void (*TexImage1D)(GLenum, GLint, GLint, GLsizei, GLint, GLenum, GLenum, const void *);
typedef void (*TexBuffer)(GLenum, GLenum, GLuint);
typedef void (*GetTexLevelParameteriv)(GLenum, GLint, GLenum, GLint *);
typedef void (*CopyTexImage1D)(GLenum, GLint, GLenum, GLint, GLint, GLsizei, GLint);
#define GL_BGR_ 0x80E0
#define GL_BGRA_ 0x80E1
#define GL_BGRA_INTEGER_ 0x8D9B
#define GL_GREEN_ 0x1904
#define GL_UNSIGNED_BYTE_3_3_2_ 0x8032
#define GL_UNSIGNED_INT_8_8_8_8_ 0x8035
#define GL_UNSIGNED_INT_8_8_8_8_REV_ 0x8367
#define GL_UNSIGNED_SHORT_5_6_5_REV_ 0x8364
#define GL_UNSIGNED_SHORT_1_5_5_5_REV_ 0x8366
#define GL_R3_G3_B2_ 0x2A10
#define GL_RGBA16_ 0x805B
#define GL_CLAMP_TO_BORDER_ 0x812D
#define GL_TEXTURE_BORDER_COLOR_ 0x1004
#define GL_TEXTURE_WIDTH_ 0x1000
#define GL_TEXTURE_INTERNAL_FORMAT_ 0x1003
#define GL_TEXTURE_RED_SIZE_ 0x805C
#define GL_TEXTURE_GREEN_SIZE_ 0x805D
#define GL_TEXTURE_ALPHA_SIZE_ 0x805F
#define GL_TEXTURE_DEPTH_SIZE_ 0x884A
#define GL_TEXTURE_RED_TYPE_ 0x8C10
#define GL_TEXTURE_COMPRESSED_ 0x86A1
#define GL_TEXTURE_COMPRESSED_IMAGE_SIZE_ 0x86A0
#define GL_UNSIGNED_NORMALIZED_ 0x8C17
#define GL_COMPRESSED_RED_RGTC1_ 0x8DBB
#define GL_COMPRESSED_RG_RGTC2_ 0x8DBD

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

// Whether every channel is within `slack`.
static int near(uint32_t a, uint32_t b, int slack) {
    for (int k = 0; k < 32; k += 8) if (abs((int)(a >> k & 255) - (int)(b >> k & 255)) > slack) return 0;
    return 1;
}
static void check_near(int w, int h, const uint32_t *expected, int slack, int line) {
    glViewport(0, 0, w, h);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    uint32_t got[W * H];
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum e = glGetError();
    if (e != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, e); exit(1); }
    for (int i = 0; i < w * h; i++)
        if (!near(got[i], expected[i], slack)) {
            fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % w, i / w, got[i], expected[i]);
            exit(1);
        }
}
static void check(int w, int h, const uint32_t *expected, int line) { check_near(w, h, expected, 0, line); }

static GLuint program_of(const char *fs_text) {
    static const char *vs_text =
        "#version 330 core\n"
        "in vec2 corner;\n"
        "void main() { gl_Position = vec4(corner, 0.0, 1.0); }\n";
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
    EXPECT(linked);
    glUseProgram(program);
    return program;
}

static GLuint texture_of(GLenum target) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(target, t);
    if (target != GL_TEXTURE_BUFFER_) {
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    return t;
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);
    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    TexImage1D tex_image_1d = (TexImage1D)eglGetProcAddress("glTexImage1D");
    TexBuffer tex_buffer = (TexBuffer)eglGetProcAddress("glTexBuffer");
    EXPECT(tex_image_1d && tex_buffer);
    static const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint vertex_array = 0, quad = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    glGenBuffers(1, &quad);
    glBindBuffer(GL_ARRAY_BUFFER, quad);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    uint32_t texels[32], expected[32];
    for (int i = 0; i < 32; i++) texels[i] = rgba(10 + 7u * (unsigned)i, 200 - 5u * (unsigned)i, 30 + 3u * (unsigned)i, 255);

    // 1D: texelFetch along x, and texture() at texel centers.
    GLuint t = texture_of(GL_TEXTURE_1D_);
    tex_image_1d(GL_TEXTURE_1D_, 0, GL_RGBA8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    NO_ERROR();
    GLint value = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_1D_, &value); EXPECT(value == (GLint)t);
    program_of("#version 330 core\nuniform sampler1D t;\nout vec4 color;\nvoid main() { color = texelFetch(t, int(gl_FragCoord.x), 0); }\n");
    for (int i = 0; i < 8; i++) expected[i] = texels[i];
    check(8, 1, expected, __LINE__);
    program_of("#version 330 core\nuniform sampler1D t;\nout vec4 color;\nvoid main() { color = texture(t, gl_FragCoord.x / 8.0); }\n");
    check(8, 1, expected, __LINE__);
    glDeleteTextures(1, &t);

    // A 1D array of 3 layers of 4 (glTexImage2D's rows), then layer 2 replaced by layer 0's texels.
    t = texture_of(GL_TEXTURE_1D_ARRAY_);
    glTexImage2D(GL_TEXTURE_1D_ARRAY_, 0, GL_RGBA8, 4, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    NO_ERROR();
    program_of("#version 330 core\nuniform sampler1DArray t;\nout vec4 color;\n"
        "void main() { color = texelFetch(t, ivec2(gl_FragCoord.xy), 0); }\n");
    for (int i = 0; i < 12; i++) expected[i] = texels[i];
    check(4, 3, expected, __LINE__);
    glTexSubImage2D(GL_TEXTURE_1D_ARRAY_, 0, 0, 2, 4, 1, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    for (int i = 0; i < 4; i++) expected[8 + i] = texels[i];
    check(4, 3, expected, __LINE__);
    glDeleteTextures(1, &t);

    // A rectangle: texture() at texel coordinates, texelFetch; its defaults, its one level and its rules.
    GLuint rectangle = 0;
    glGenTextures(1, &rectangle);
    glBindTexture(GL_TEXTURE_RECTANGLE_, rectangle);
    glGetTexParameteriv(GL_TEXTURE_RECTANGLE_, GL_TEXTURE_MIN_FILTER, &value); EXPECT(value == GL_LINEAR);
    glGetTexParameteriv(GL_TEXTURE_RECTANGLE_, GL_TEXTURE_WRAP_S, &value); EXPECT(value == GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_RECTANGLE_, 0, GL_RGBA8, 4, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glTexParameteri(GL_TEXTURE_RECTANGLE_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_RECTANGLE_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    NO_ERROR();
    program_of("#version 330 core\nuniform sampler2DRect t;\nout vec4 color;\nvoid main() { color = texture(t, gl_FragCoord.xy); }\n");
    for (int i = 0; i < 8; i++) expected[i] = texels[i];
    check(4, 2, expected, __LINE__);
    program_of("#version 330 core\nuniform sampler2DRect t;\nout vec4 color;\nvoid main() { color = texelFetch(t, ivec2(gl_FragCoord.xy)); }\n");
    check(4, 2, expected, __LINE__);
    glGetIntegerv(GL_TEXTURE_BINDING_RECTANGLE_, &value); EXPECT(value == (GLint)rectangle);
    glTexImage2D(GL_TEXTURE_RECTANGLE_, 1, GL_RGBA8, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glTexParameteri(GL_TEXTURE_RECTANGLE_, GL_TEXTURE_WRAP_S, GL_REPEAT);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glTexParameteri(GL_TEXTURE_RECTANGLE_, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glDeleteTextures(1, &rectangle);

    // Buffer textures: RGBA32F texels, then the buffer rewritten between draws; R32UI through an unsigned sampler.
    float floats[32];
    for (int i = 0; i < 32; i++) floats[i] = (float)((i * 7) % 16) / 15.0f;
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_TEXTURE_BUFFER_, buffer);
    glBufferData(GL_TEXTURE_BUFFER_, sizeof floats, floats, GL_DYNAMIC_DRAW);
    t = texture_of(GL_TEXTURE_BUFFER_);
    tex_buffer(GL_TEXTURE_BUFFER_, GL_RGBA32F, buffer);
    NO_ERROR();
    glGetIntegerv(GL_TEXTURE_BINDING_BUFFER_, &value); EXPECT(value == (GLint)t);
    program_of("#version 330 core\nuniform samplerBuffer t;\nout vec4 color;\nvoid main() { color = texelFetch(t, int(gl_FragCoord.x)); }\n");
    for (int i = 0; i < 8; i++)
        expected[i] = rgba((unsigned)(floats[4 * i] * 255 + 0.5f), (unsigned)(floats[4 * i + 1] * 255 + 0.5f), (unsigned)(floats[4 * i + 2] * 255 + 0.5f),
            (unsigned)(floats[4 * i + 3] * 255 + 0.5f));
    check(8, 1, expected, __LINE__);
    // Rewritten while a draw still reads it (the buffer moves to new memory): row 0 the old texels, row 1 the new.
    glViewport(0, 0, 8, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    for (int i = 0; i < 32; i++) floats[i] = 1.0f - floats[i];
    glBufferSubData(GL_TEXTURE_BUFFER_, 0, sizeof floats, floats);
    glViewport(0, 1, 8, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    uint32_t rows[16];
    glReadPixels(0, 0, 8, 2, GL_RGBA, GL_UNSIGNED_BYTE, rows);
    NO_ERROR();
    for (int i = 0; i < 8; i++) {
        uint32_t fresh = rgba((unsigned)(floats[4 * i] * 255 + 0.5f), (unsigned)(floats[4 * i + 1] * 255 + 0.5f), (unsigned)(floats[4 * i + 2] * 255 + 0.5f),
            (unsigned)(floats[4 * i + 3] * 255 + 0.5f));
        if (rows[i] != expected[i] || rows[8 + i] != fresh) {
            fprintf(stderr, "line %d: texel %d: %08x and %08x, expected %08x and %08x\n", __LINE__, i, rows[i], rows[8 + i], expected[i], fresh);
            exit(1);
        }
    }
    uint32_t words[8];
    for (int i = 0; i < 8; i++) words[i] = 4000000000u + 17u * (unsigned)i;
    GLuint uints = 0;
    glGenBuffers(1, &uints);
    glBindBuffer(GL_TEXTURE_BUFFER_, uints);
    glBufferData(GL_TEXTURE_BUFFER_, sizeof words, words, GL_STATIC_DRAW);
    tex_buffer(GL_TEXTURE_BUFFER_, GL_R32UI, uints);
    program_of("#version 330 core\nuniform usamplerBuffer t;\nout vec4 color;\n"
        "void main() { color = vec4(float(texelFetch(t, int(gl_FragCoord.x)).r - 4000000000u) / 255.0, 0.0, 0.0, 1.0); }\n");
    for (int i = 0; i < 8; i++) expected[i] = rgba(17u * (unsigned)i, 0, 0, 255);
    check(8, 1, expected, __LINE__);
    tex_buffer(GL_TEXTURE_BUFFER_, GL_RGB8, uints);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    tex_buffer(GL_TEXTURE_BUFFER_, GL_R32UI, 12345);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE_, &value); EXPECT(value >= 65536);
    glDeleteTextures(1, &t);

    // A 16-bit normalized format.
    uint16_t shorts[8];
    for (int i = 0; i < 8; i++) shorts[i] = (uint16_t)(257u * (20u + 30u * (unsigned)i));
    t = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16_, 8, 1, 0, GL_RED, GL_UNSIGNED_SHORT, shorts);
    NO_ERROR();
    program_of("#version 330 core\nuniform sampler2D t;\nout vec4 color;\nvoid main() { color = texelFetch(t, ivec2(gl_FragCoord.xy), 0); }\n");
    for (int i = 0; i < 8; i++) expected[i] = rgba(20u + 30u * (unsigned)i, 0, 0, 255);
    check(8, 1, expected, __LINE__);
    glDeleteTextures(1, &t);

    // Desktop uploads into RGBA8 (and others), 8 texels each, read back by texelFetch.
    GetTexLevelParameteriv level_parameter = (GetTexLevelParameteriv)eglGetProcAddress("glGetTexLevelParameteriv");
    CopyTexImage1D copy_1d = (CopyTexImage1D)eglGetProcAddress("glCopyTexImage1D");
    EXPECT(level_parameter && copy_1d);
    GLuint fetch = program_of("#version 330 core\nuniform sampler2D t;\nout vec4 color;\nvoid main() { color = texelFetch(t, ivec2(gl_FragCoord.xy), 0); }\n");
    uint8_t rgba8[32], bgra8[32], bgr8[24];
    uint32_t words_rev[8], words_fwd[8];
    float rgba_floats[32];
    for (int i = 0; i < 8; i++) {
        unsigned r = 12u + 29u * (unsigned)i, g = 200u - 17u * (unsigned)i, b = 33u + 7u * (unsigned)i, a = 255u - 31u * (unsigned)i;
        uint8_t px[4] = {(uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)a};
        memcpy(rgba8 + 4 * i, px, 4);
        bgra8[4 * i] = (uint8_t)b; bgra8[4 * i + 1] = (uint8_t)g; bgra8[4 * i + 2] = (uint8_t)r; bgra8[4 * i + 3] = (uint8_t)a;
        bgr8[3 * i] = (uint8_t)b; bgr8[3 * i + 1] = (uint8_t)g; bgr8[3 * i + 2] = (uint8_t)r;
        words_rev[i] = (a << 24) | (r << 16) | (g << 8) | b;
        words_fwd[i] = (r << 24) | (g << 16) | (b << 8) | a;
        for (int k = 0; k < 4; k++) rgba_floats[4 * i + k] = (float)px[k] / 255.0f;
        expected[i] = rgba(r, g, b, a);
    }
    struct { GLenum internal, format, type; const void *data; } uploads[] = {
        {GL_RGBA8, GL_BGRA_, GL_UNSIGNED_INT_8_8_8_8_REV_, words_rev}, {GL_RGBA8, GL_BGRA_, GL_UNSIGNED_BYTE, bgra8},
        {GL_RGBA8, GL_RGBA, GL_UNSIGNED_INT_8_8_8_8_, words_fwd}, {GL_RGBA8, GL_RGBA, GL_FLOAT, rgba_floats},
    };
    for (unsigned u = 0; u < sizeof uploads / sizeof uploads[0]; u++) {
        t = texture_of(GL_TEXTURE_2D);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)uploads[u].internal, 8, 1, 0, uploads[u].format, uploads[u].type, uploads[u].data);
        NO_ERROR();
        glUseProgram(fetch);
        check(8, 1, expected, __LINE__);
        glDeleteTextures(1, &t);
    }
    // BGR bytes (alpha 1) and a single green.
    uint32_t opaque[8], green[8];
    for (int i = 0; i < 8; i++) { opaque[i] = expected[i] | 0xFF000000u; green[i] = rgba(0, rgba8[4 * i + 1], 0, 255); }
    t = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 1, 0, GL_BGR_, GL_UNSIGNED_BYTE, bgr8);
    check(8, 1, opaque, __LINE__);
    uint8_t greens[8];
    for (int i = 0; i < 8; i++) greens[i] = rgba8[4 * i + 1];
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 1, 0, GL_GREEN_, GL_UNSIGNED_BYTE, greens);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    check(8, 1, green, __LINE__);
    // Reversed packings: 5-6-5 (red in the low bits) and 1-5-5-5 of BGRA (blue in the low bits), and 3-3-2.
    uint16_t shorts565[8], shorts1555[8];
    uint8_t bytes332[8];
    uint32_t want565[8], want1555[8], want332[8];
    for (int i = 0; i < 8; i++) {
        unsigned r5 = (unsigned)(i * 4 + 1) & 31, g6 = (unsigned)(i * 9 + 3) & 63, b5 = (unsigned)(31 - i * 3) & 31, a1 = (unsigned)i & 1;
        shorts565[i] = (uint16_t)((b5 << 11) | (g6 << 5) | r5);
        shorts1555[i] = (uint16_t)((a1 << 15) | (r5 << 10) | ((g6 >> 1) << 5) | b5);
        bytes332[i] = (uint8_t)(((unsigned)i << 5) | (((unsigned)(7 - i)) << 2) | ((unsigned)i & 3));
        want565[i] = rgba((r5 * 255 + 15) / 31, (g6 * 255 + 31) / 63, (b5 * 255 + 15) / 31, 255);
        want1555[i] = rgba((r5 * 255 + 15) / 31, ((g6 >> 1) * 255 + 15) / 31, (b5 * 255 + 15) / 31, a1 * 255);
        want332[i] = rgba(((unsigned)i * 255 + 3) / 7, ((unsigned)(7 - i) * 255 + 3) / 7, ((unsigned)(i & 3) * 255 + 1) / 3, 255);
    }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB565, 8, 1, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5_REV_, shorts565);
    check_near(8, 1, want565, 1, __LINE__);   // 5 and 6 bits widen within 1
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB5_A1, 8, 1, 0, GL_BGRA_, GL_UNSIGNED_SHORT_1_5_5_5_REV_, shorts1555);
    check_near(8, 1, want1555, 1, __LINE__);   // 5 and 6 bits widen within 1
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R3_G3_B2_, 8, 1, 0, GL_RGB, GL_UNSIGNED_BYTE_3_3_2_, bytes332);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    check(8, 1, want332, __LINE__);
    // 32-bit integers into 16-bit normalized texels (c / (2^32 - 1)).
    uint32_t wide[32];
    for (int i = 0; i < 32; i++) wide[i] = (uint32_t)rgba8[i] * 0x01010101u;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16_, 8, 1, 0, GL_RGBA, GL_UNSIGNED_INT, wide);
    check(8, 1, expected, __LINE__);
    // Integer BGRA into RGBA8UI.
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, 8, 1, 0, GL_BGRA_INTEGER_, GL_UNSIGNED_BYTE, bgra8);
    NO_ERROR();
    program_of("#version 330 core\nuniform usampler2D t;\nout vec4 color;\nvoid main() { color = vec4(texelFetch(t, ivec2(gl_FragCoord.xy), 0)) / 255.0; }\n");
    check(8, 1, expected, __LINE__);
    // Integer data into a float format, and the reverse, are refused.
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 1, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, rgba8);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, 8, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba8);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 1, 0, GL_RGB, GL_UNSIGNED_INT_8_8_8_8_, words_fwd);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glDeleteTextures(1, &t);

    // Border colors: outside a 2x1 texture clamped to its border, white; then a color the targets' samplers lack
    // (borders.c reads them every way).
    t = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba8);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_);
    const float white[4] = {1, 1, 1, 1}, dim[4] = {0.1f, 0.2f, 0.3f, 0.8f};
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_, white);
    program_of("#version 330 core\nuniform sampler2D t;\nout vec4 color;\nvoid main() { color = texture(t, vec2(-0.5 + gl_FragCoord.x * 0.0, 0.5)); }\n");
    expected[0] = rgba(255, 255, 255, 255);
    check(1, 1, expected, __LINE__);
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_, dim);
    expected[0] = rgba(26, 51, 77, 204);
    check_near(1, 1, expected, 1, __LINE__);
    float border[4] = {0, 0, 0, 0};
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_, border);
    EXPECT(border[0] == dim[0] && border[1] == dim[1] && border[2] == dim[2] && border[3] == dim[3]);

    // Level queries: an RGBA8 level, an RGB565 one, a 32-bit float one, a depth one, and an undefined level.
    GLint q = 0;
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH_, &q); EXPECT(q == 2);
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT_, &q); EXPECT(q == GL_RGBA8);
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_RED_SIZE_, &q); EXPECT(q == 8);
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_RED_TYPE_, &q); EXPECT(q == GL_UNSIGNED_NORMALIZED_);
    level_parameter(GL_TEXTURE_2D, 1, GL_TEXTURE_WIDTH_, &q); EXPECT(q == 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB565, 2, 1, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, shorts565);
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_GREEN_SIZE_, &q); EXPECT(q == 6);
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_ALPHA_SIZE_, &q); EXPECT(q == 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 2, 1, 0, GL_RED, GL_FLOAT, rgba_floats);
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_RED_SIZE_, &q); EXPECT(q == 32);
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_RED_TYPE_, &q); EXPECT(q == GL_FLOAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 2, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, words_fwd);
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_DEPTH_SIZE_, &q); EXPECT(q >= 24);
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED_, &q); EXPECT(q == 0);
    NO_ERROR();
    glDeleteTextures(1, &t);

    // RGTC: a BC4 block of one value (both ends, every index 0: the first end) and a BC5 block of two.
    uint8_t bc4[8] = {200, 100, 0, 0, 0, 0, 0, 0}, bc5[16] = {40, 10, 0, 0, 0, 0, 0, 0, 120, 30, 0, 0, 0, 0, 0, 0};
    t = texture_of(GL_TEXTURE_2D);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RED_RGTC1_, 4, 4, 0, 8, bc4);
    NO_ERROR();
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED_, &q); EXPECT(q == 1);
    level_parameter(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED_IMAGE_SIZE_, &q); EXPECT(q == 8);
    glUseProgram(fetch);
    for (int i = 0; i < 16; i++) expected[i] = rgba(200, 0, 0, 255);
    check(4, 4, expected, __LINE__);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RG_RGTC2_, 4, 4, 0, 16, bc5);
    for (int i = 0; i < 16; i++) expected[i] = rgba(40, 120, 0, 255);
    check(4, 4, expected, __LINE__);
    glDeleteTextures(1, &t);

    // LOD bias: taken and read back (not yet applied).
    t = texture_of(GL_TEXTURE_2D);
    glTexParameterf(GL_TEXTURE_2D, 0x8501, 1.5f);
    float bias = 0;
    glGetTexParameterfv(GL_TEXTURE_2D, 0x8501, &bias);
    EXPECT(bias == 1.5f);
    NO_ERROR();
    glDeleteTextures(1, &t);

    // A row of the framebuffer (cleared to a color) copied into a 1D texture.
    t = texture_of(GL_TEXTURE_1D_);
    glViewport(0, 0, W, H);
    glClearColor(0.2f, 0.4f, 0.6f, 0.8f);
    glClear(GL_COLOR_BUFFER_BIT);
    copy_1d(GL_TEXTURE_1D_, 0, GL_RGBA8, 0, 0, 8, 0);
    NO_ERROR();
    program_of("#version 330 core\nuniform sampler1D t;\nout vec4 color;\nvoid main() { color = texelFetch(t, int(gl_FragCoord.x), 0); }\n");
    for (int i = 0; i < 8; i++) expected[i] = rgba(51, 102, 153, 204);
    check(8, 1, expected, __LINE__);
    glDeleteTextures(1, &t);

    // A 1D depth texture read (its red the depth); a 2D depth texture swizzled (A, B, G, R), reading (1, 0, 0, d); an
    // R8_SNORM texture rendered into (cleared to -0.5, its right half drawn 0.5) and read back as floats.
    t = texture_of(GL_TEXTURE_1D_);
    const float line_depths[8] = {0.0f, 0.2f, 0.4f, 0.6f, 0.8f, 1.0f, 1.0f, 1.0f};
    tex_image_1d(GL_TEXTURE_1D_, 0, GL_DEPTH_COMPONENT32F, 8, 0, GL_DEPTH_COMPONENT, GL_FLOAT, line_depths);
    NO_ERROR();
    program_of("#version 330 core\nuniform sampler1D t;\nout vec4 color;\nvoid main() { color = texelFetch(t, int(gl_FragCoord.x), 0); }\n");
    const unsigned line_reds[8] = {0, 51, 102, 153, 204, 255, 255, 255};
    for (int i = 0; i < 8; i++) expected[i] = rgba(line_reds[i], 0, 0, 255);
    check(8, 1, expected, __LINE__);
    glDeleteTextures(1, &t);
    t = texture_of(GL_TEXTURE_2D);
    float plane[16];
    for (int i = 0; i < 16; i++) plane[i] = 0.4f;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, 4, 4, 0, GL_DEPTH_COMPONENT, GL_FLOAT, plane);
    const GLint reversed[4] = {GL_ALPHA, GL_BLUE, GL_GREEN, GL_RED};
    glTexParameteriv(GL_TEXTURE_2D, 0x8E46, reversed);
    program_of("#version 330 core\nuniform sampler2D t;\nout vec4 color;\nvoid main() { color = texelFetch(t, ivec2(gl_FragCoord.xy), 0) * 0.5 + texture(t, gl_FragCoord.xy / 4.0) * 0.5; }\n");
    for (int i = 0; i < 16; i++) expected[i] = rgba(255, 0, 0, 102);
    check(4, 4, expected, __LINE__);
    glDeleteTextures(1, &t);
    t = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8_SNORM, 4, 4, 0, GL_RED, GL_BYTE, NULL);
    GLuint snorm_fb = 0;
    glGenFramebuffers(1, &snorm_fb);
    glBindFramebuffer(GL_FRAMEBUFFER, snorm_fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, 4, 4);
    glClearColor(-0.5f, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    program_of("#version 330 core\nout vec4 color;\nvoid main() { color = vec4(gl_FragCoord.x >= 2.0 ? 0.5 : -0.5); }\n");
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    float snorms[16 * 4];
    // Read unclamped (GL_CLAMP_READ_COLOR's default, GL_FIXED_ONLY, clamps signed normalized buffers to [0, 1]).
    typedef void (*ClampColor)(GLenum, GLenum);
    ClampColor clamp_color = (ClampColor)eglGetProcAddress("glClampColor");
    clamp_color(0x891C, GL_FALSE);
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_FLOAT, snorms);
    clamp_color(0x891C, 0x891D);
    NO_ERROR();
    // -0.5 and 0.5 as 8-bit signed normalized values: -64 / 127 and 64 / 127, or 63's (63.5 rounds either way).
    for (int i = 0; i < 16; i++) {
        const float sign = (i % 4) >= 2 ? 1.0f : -1.0f;
        EXPECT(snorms[4 * i] == sign * 64.0f / 127.0f || snorms[4 * i] == sign * 63.0f / 127.0f);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &snorm_fb);
    glDeleteTextures(1, &t);

    // Samplers passed through two functions, each keeping what its binding decides: unit 0's LOD bias, which takes its second level, and
    // unit 1's border color.
    GLuint passed[2] = {0, 0};
    const uint32_t first_level[4] = {rgba(255, 0, 0, 255), rgba(255, 0, 0, 255), rgba(255, 0, 0, 255), rgba(255, 0, 0, 255)};
    const uint32_t second_level = rgba(0, 255, 0, 255), inside = rgba(0, 0, 255, 255);
    const float border_color[4] = {0.2f, 0.4f, 0.6f, 0.8f};
    passed[0] = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, first_level);
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &second_level);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1);
    glTexParameterf(GL_TEXTURE_2D, 0x8501 /* GL_TEXTURE_LOD_BIAS */, 1);
    glActiveTexture(GL_TEXTURE1);
    passed[1] = texture_of(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &inside);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_);
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_, border_color);
    GLuint nested = program_of("#version 330 core\nuniform sampler2D a, b;\nout vec4 color;\n"
        "vec4 look(sampler2D map, vec2 at) { return texture(map, at); }\n"
        "vec4 through(sampler2D map, vec2 at) { return look(map, at); }\n"
        "vec4 other(vec2 at) { return look(b, at); }\n"
        "void main() {\n"
        "    vec4 one = through(a, gl_FragCoord.xy / 2.0), two = through(b, vec2(gl_FragCoord.x - 2.0, 0.5)), three = other(vec2(gl_FragCoord.x - 2.0, 0.5));\n"
        "    color = gl_FragCoord.x < 2.0 ? one : gl_FragCoord.y < 1.0 ? two : three;\n"
        "}\n");
    glUniform1i(glGetUniformLocation(nested, "a"), 0);
    glUniform1i(glGetUniformLocation(nested, "b"), 1);
    for (int i = 0; i < 8; i++) expected[i] = i % 4 < 2 ? second_level : i % 4 == 2 ? inside : rgba(51, 102, 153, 204);
    check(4, 2, expected, __LINE__);
    glActiveTexture(GL_TEXTURE0);
    glDeleteTextures(2, passed);

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_texture_desktop: ok");
    return 0;
}
