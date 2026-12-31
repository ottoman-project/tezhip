// Tezhip's texture formats, parameters and sampler objects of ES 3.0 and GL 3.3 core, in
// ES 3.0 and GL 3.3 core contexts, every pixel checked against values computed here. Each case
// draws a texture's texels a pixel each (texelFetch, or textureLod at texel centers) through a float, integer or shadow
// sampler, scaled into the RGBA8 surface:
// - sized formats of every kind from their client types: normalized, signed normalized, sRGB, packed, half and full
//   floats, small floats and shared exponents, integers of each width and sign, depths (read as floats and compared by a
//   shadow sampler); ES 2.0's unsized formats and their swizzles;
// - swizzle parameters; base and maximum levels and LOD clamps, a texture whose base level is above level 0 before level
//   0 exists; sampler objects over a texture's own state; glTexStorage2D (2D and cube, half floats) and its errors; the
//   unpack state (row length, skipped rows and pixels) and pixel unpack buffers; glGenerateMipmap from a base level;
//   incomplete integer textures; two sampler types on one unit;
// - GL 3.3 core: 32-bit floats filtered linearly (incomplete in ES);
// - ES 2.0: ES 3.0's formats, targets and commands refused.
#define EGL_EGLEXT_PROTOTYPES 1
#include <math.h>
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

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

// A float as the surface stores it.
static unsigned byte_of(double v) {
    if (v <= 0) return 0;
    if (v >= 1) return 255;
    return (unsigned)floor(v * 255 + 0.5);
}

// Draws the bound program over `w` by `h` pixels and checks them against `expected` (rows from the bottom), each
// component within `slack`.
static void check(int w, int h, const uint32_t *expected, unsigned slack, int line) {
    glViewport(0, 0, w, h);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    uint32_t got[W * H];
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum e = glGetError();
    if (e != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, e); exit(1); }
    for (int i = 0; i < w * h; i++) {
        for (int k = 0; k < 4; k++) {
            int a = (int)((got[i] >> (8 * k)) & 255), b = (int)((expected[i] >> (8 * k)) & 255);
            if (abs(a - b) > (int)slack) {
                fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % w, i / w, got[i], expected[i]);
                exit(1);
            }
        }
    }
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
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    return program;
}

static const char *quad_vertex =
    "#version 300 es\n"
    "in vec2 corner;\n"
    "void main() { gl_Position = vec4(corner, 0.0, 1.0); }\n";
// Texel fetches: each pixel its texel of level `lod`, as (texel * mul + offset) / 255 (integers) or texel * mul + offset.
static const char *fetch_float =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler2D t;\n"
    "uniform int lod;\n"
    "uniform vec4 mul;\n"
    "uniform vec4 offset;\n"
    "out vec4 color;\n"
    "void main() { color = texelFetch(t, ivec2(gl_FragCoord.xy), lod) * mul + offset; }\n";
static const char *fetch_int =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp isampler2D t;\n"
    "uniform vec4 mul;\n"
    "uniform vec4 offset;\n"
    "out vec4 color;\n"
    "void main() { color = (vec4(texelFetch(t, ivec2(gl_FragCoord.xy), 0)) * mul + offset) / 255.0; }\n";
static const char *fetch_uint =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp usampler2D t;\n"
    "uniform vec4 mul;\n"
    "uniform vec4 offset;\n"
    "out vec4 color;\n"
    "void main() { color = (vec4(texture(t, (gl_FragCoord.xy) / vec2(textureSize(t, 0)))) * mul + offset) / 255.0; }\n";
// textureLod at each pixel's texel center of a `size` texture.
static const char *lod_float =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler2D t;\n"
    "uniform float lod;\n"
    "uniform vec2 size;\n"
    "uniform vec2 shift;\n"
    "out vec4 color;\n"
    "void main() { color = textureLod(t, gl_FragCoord.xy / size + shift, lod); }\n";
// A shadow lookup at each texel center, against `ref`.
static const char *shadow_float =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler2DShadow t;\n"
    "uniform vec2 size;\n"
    "uniform float ref;\n"
    "out vec4 color;\n"
    "void main() { color = vec4(texture(t, vec3(gl_FragCoord.xy / size, ref))); }\n";
// A cube's faces, a pixel each (+x, -x, +y, -y, +z, -z).
static const char *cube_float =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp samplerCube t;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    int f = int(gl_FragCoord.x);\n"
    "    vec3 d = f == 0 ? vec3(1, 0.1, 0.2) : f == 1 ? vec3(-1, 0.1, 0.2) : f == 2 ? vec3(0.1, 1, 0.2) :\n"
    "        f == 3 ? vec3(0.1, -1, 0.2) : f == 4 ? vec3(0.1, 0.2, 1) : vec3(0.1, 0.2, -1);\n"
    "    color = texture(t, d);\n"
    "}\n";
// Two sampler types on unit 0.
static const char *mixed_float =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler2D a;\n"
    "uniform highp isampler2D b;\n"
    "out vec4 color;\n"
    "void main() { color = texelFetch(a, ivec2(0), 0) + vec4(texelFetch(b, ivec2(0), 0)); }\n";

static GLuint p_float, p_int, p_uint, p_lod, p_shadow, p_cube;

static void use_fetch(GLuint p, float mul, float offset) {
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "t"), 0);
    GLint lod = glGetUniformLocation(p, "lod");
    if (lod >= 0) glUniform1i(lod, 0);
    glUniform4f(glGetUniformLocation(p, "mul"), mul, mul, mul, mul);
    glUniform4f(glGetUniformLocation(p, "offset"), offset, offset, offset, offset);
}

static GLuint texture_2d(void) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

// A 4 by 2 texture of `internal` from `data` (format, type) fetched by `p`, checked against `expected`.
static void format_case(GLenum internal, GLenum format, GLenum type, const void *data, GLuint p, float mul, float offset,
    const uint32_t expected[8], unsigned slack, int line) {
    GLuint t = texture_2d();
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internal, 4, 2, 0, format, type, data);
    GLenum e = glGetError();
    if (e != GL_NO_ERROR) { fprintf(stderr, "line %d: glTexImage2D: GL error 0x%x\n", line, e); exit(1); }
    use_fetch(p, mul, offset);
    check(4, 2, expected, slack, line);
    glDeleteTextures(1, &t);
}

static uint16_t half_of(float f) {
    // Exact for the values used here (normal halves).
    uint32_t bits;
    memcpy(&bits, &f, 4);
    if (f == 0) return 0;
    return (uint16_t)(((bits >> 16) & 0x8000) | ((((bits >> 23) & 255) - 112) << 10) | ((bits >> 13) & 1023));
}

static double srgb_linear(unsigned c) {
    double v = c / 255.0;
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

static void formats(void) {
    uint32_t expected[8];
    // Normalized and sRGB bytes.
    uint8_t bytes[32];
    for (int i = 0; i < 32; i++) bytes[i] = (uint8_t)(i * 37 + 11);
    for (int i = 0; i < 8; i++) expected[i] = rgba(bytes[4 * i], bytes[4 * i + 1], bytes[4 * i + 2], bytes[4 * i + 3]);
    format_case(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, bytes, p_float, 1, 0, expected, 0, __LINE__);
    format_case(GL_RGBA, GL_RGBA, GL_UNSIGNED_BYTE, bytes, p_float, 1, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) expected[i] = rgba(bytes[3 * i], bytes[3 * i + 1], bytes[3 * i + 2], 255);
    format_case(GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE, bytes, p_float, 1, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) expected[i] = rgba(bytes[2 * i], bytes[2 * i + 1], 0, 255);
    format_case(GL_RG8, GL_RG, GL_UNSIGNED_BYTE, bytes, p_float, 1, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) expected[i] = rgba(bytes[i], 0, 0, 255);
    format_case(GL_R8, GL_RED, GL_UNSIGNED_BYTE, bytes, p_float, 1, 0, expected, 0, __LINE__);
    // ES 2.0's unsized formats read through their swizzles: L as (l, l, l, 1), A as (0, 0, 0, a), LA as (l, l, l, a).
    for (int i = 0; i < 8; i++) expected[i] = rgba(bytes[i], bytes[i], bytes[i], 255);
    format_case(GL_LUMINANCE, GL_LUMINANCE, GL_UNSIGNED_BYTE, bytes, p_float, 1, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) expected[i] = rgba(0, 0, 0, bytes[i]);
    format_case(GL_ALPHA, GL_ALPHA, GL_UNSIGNED_BYTE, bytes, p_float, 1, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) expected[i] = rgba(bytes[2 * i], bytes[2 * i], bytes[2 * i], bytes[2 * i + 1]);
    format_case(GL_LUMINANCE_ALPHA, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, bytes, p_float, 1, 0, expected, 0, __LINE__);
    // sRGB decodes to linear (the surface stores it linear); within 1 of the formula.
    for (int i = 0; i < 8; i++)
        expected[i] = rgba(byte_of(srgb_linear(bytes[4 * i])), byte_of(srgb_linear(bytes[4 * i + 1])), byte_of(srgb_linear(bytes[4 * i + 2])), bytes[4 * i + 3]);
    format_case(GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, bytes, p_float, 1, 0, expected, 1, __LINE__);
    // Signed normalized bytes: max(c / 127, -1) * 0.5 + 0.5; within 1.
    int8_t sbytes[32];
    for (int i = 0; i < 32; i++) sbytes[i] = (int8_t)(i * 9 - 128);
    for (int i = 0; i < 8; i++) {
        unsigned c[4];
        for (int k = 0; k < 4; k++) { double v = sbytes[4 * i + k] / 127.0; c[k] = byte_of((v < -1 ? -1 : v) * 0.5 + 0.5); }
        expected[i] = rgba(c[0], c[1], c[2], c[3]);
    }
    format_case(GL_RGBA8_SNORM, GL_RGBA, GL_BYTE, sbytes, p_float, 0.5f, 0.5f, expected, 1, __LINE__);
    // Packed 16-bit types, stored as they are.
    uint16_t shorts[8];
    for (int i = 0; i < 8; i++) shorts[i] = (uint16_t)(i * 0x2345 + 0x1111);
    for (int i = 0; i < 8; i++) {
        unsigned v = shorts[i];
        expected[i] = rgba(byte_of((v >> 11) / 31.0), byte_of(((v >> 5) & 63) / 63.0), byte_of((v & 31) / 31.0), 255);
    }
    format_case(GL_RGB565, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, shorts, p_float, 1, 0, expected, 1, __LINE__);
    for (int i = 0; i < 8; i++) {
        unsigned v = shorts[i];
        expected[i] = rgba(((v >> 12) & 15) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17);
    }
    format_case(GL_RGBA4, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, shorts, p_float, 1, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) {
        unsigned v = shorts[i];
        expected[i] = rgba(byte_of((v >> 11) / 31.0), byte_of(((v >> 6) & 31) / 31.0), byte_of(((v >> 1) & 31) / 31.0), (v & 1) * 255);
    }
    format_case(GL_RGB5_A1, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, shorts, p_float, 1, 0, expected, 1, __LINE__);
    // RGB565 from bytes: quantized to 5, 6, 5 bits.
    for (int i = 0; i < 8; i++) {
        unsigned r = (unsigned)floor(bytes[3 * i] / 255.0 * 31 + 0.5), g = (unsigned)floor(bytes[3 * i + 1] / 255.0 * 63 + 0.5),
            b = (unsigned)floor(bytes[3 * i + 2] / 255.0 * 31 + 0.5);
        expected[i] = rgba(byte_of(r / 31.0), byte_of(g / 63.0), byte_of(b / 31.0), 255);
    }
    format_case(GL_RGB565, GL_RGB, GL_UNSIGNED_BYTE, bytes, p_float, 1, 0, expected, 1, __LINE__);
    // 2_10_10_10.
    uint32_t words[8];
    for (int i = 0; i < 8; i++) words[i] = (uint32_t)(i * 0x13579bdfu + 0x02468aceu);
    for (int i = 0; i < 8; i++) {
        uint32_t v = words[i];
        expected[i] = rgba(byte_of((v & 1023) / 1023.0), byte_of(((v >> 10) & 1023) / 1023.0), byte_of(((v >> 20) & 1023) / 1023.0), (v >> 30) * 85);
    }
    format_case(GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, words, p_float, 1, 0, expected, 1, __LINE__);
    // Floats: halves and full floats, from both types, scaled into [0, 1] (values not near a rounding tie).
    static const float values[8] = {0.25f, 0.75f, 1.0f, 0.125f, 2.5f, 3.0f, 0.0625f, 0.875f};
    float floats[32];
    uint16_t halves[32];
    for (int i = 0; i < 32; i++) { floats[i] = values[(i * 3 + i / 4) % 8]; halves[i] = half_of(floats[i]); }
    for (int i = 0; i < 8; i++)
        expected[i] = rgba(byte_of(floats[4 * i] * 0.25), byte_of(floats[4 * i + 1] * 0.25), byte_of(floats[4 * i + 2] * 0.25), byte_of(floats[4 * i + 3] * 0.25));
    format_case(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, halves, p_float, 0.25f, 0, expected, 0, __LINE__);
    format_case(GL_RGBA16F, GL_RGBA, GL_FLOAT, floats, p_float, 0.25f, 0, expected, 0, __LINE__);
    format_case(GL_RGBA32F, GL_RGBA, GL_FLOAT, floats, p_float, 0.25f, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) expected[i] = rgba(byte_of(floats[3 * i] * 0.25), byte_of(floats[3 * i + 1] * 0.25), byte_of(floats[3 * i + 2] * 0.25), 64);
    format_case(GL_RGB16F, GL_RGB, GL_HALF_FLOAT, halves, p_float, 0.25f, 0, expected, 0, __LINE__);
    format_case(GL_RGB32F, GL_RGB, GL_FLOAT, floats, p_float, 0.25f, 0, expected, 0, __LINE__);
    // Small floats and shared exponents from floats (their values exact in both).
    format_case(GL_R11F_G11F_B10F, GL_RGB, GL_FLOAT, floats, p_float, 0.25f, 0, expected, 0, __LINE__);
    format_case(GL_RGB9_E5, GL_RGB, GL_FLOAT, floats, p_float, 0.25f, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) expected[i] = rgba(byte_of(floats[2 * i] * 0.25), byte_of(floats[2 * i + 1] * 0.25), 0, 64);
    format_case(GL_RG16F, GL_RG, GL_FLOAT, floats, p_float, 0.25f, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) expected[i] = rgba(byte_of(floats[i] * 0.25), 0, 0, 64);
    format_case(GL_R32F, GL_RED, GL_FLOAT, floats, p_float, 0.25f, 0, expected, 0, __LINE__);
    format_case(GL_R16F, GL_RED, GL_HALF_FLOAT, halves, p_float, 0.25f, 0, expected, 0, __LINE__);
    // Integers: unsigned bytes, signed bytes, 16- and 32-bit, an RGB integer format's alpha of 1, and 10-10-10-2.
    for (int i = 0; i < 8; i++) expected[i] = rgba(bytes[4 * i], bytes[4 * i + 1], bytes[4 * i + 2], bytes[4 * i + 3]);
    format_case(GL_RGBA8UI, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, bytes, p_uint, 1, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) expected[i] = rgba(bytes[3 * i], bytes[3 * i + 1], bytes[3 * i + 2], 1);
    format_case(GL_RGB8UI, GL_RGB_INTEGER, GL_UNSIGNED_BYTE, bytes, p_uint, 1, 0, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) expected[i] = rgba((unsigned)(sbytes[2 * i] + 128), (unsigned)(sbytes[2 * i + 1] + 128), 128, 129);
    format_case(GL_RG8I, GL_RG_INTEGER, GL_BYTE, sbytes, p_int, 1, 128, expected, 0, __LINE__);
    uint16_t wide16[32];
    for (int i = 0; i < 32; i++) wide16[i] = (uint16_t)(((i * 7) % 250) * 32);
    for (int i = 0; i < 8; i++) expected[i] = rgba(wide16[4 * i] / 32, wide16[4 * i + 1] / 32, wide16[4 * i + 2] / 32, wide16[4 * i + 3] / 32);
    format_case(GL_RGBA16UI, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, wide16, p_uint, 1.0f / 32, 0, expected, 0, __LINE__);
    int32_t wide32[32];
    for (int i = 0; i < 32; i++) wide32[i] = -((i * 11) % 250) * 1024;
    for (int i = 0; i < 8; i++)
        expected[i] = rgba((unsigned)(-wide32[4 * i] / 1024), (unsigned)(-wide32[4 * i + 1] / 1024), (unsigned)(-wide32[4 * i + 2] / 1024), (unsigned)(-wide32[4 * i + 3] / 1024));
    format_case(GL_RGBA32I, GL_RGBA_INTEGER, GL_INT, wide32, p_int, -1.0f / 1024, 0, expected, 0, __LINE__);
    // 32-bit values near the top (exact as floats: multiples of 2^24), scaled by 2^-24 less 200.
    uint32_t r32[8];
    for (int i = 0; i < 8; i++) r32[i] = 0xF0000000u + (uint32_t)i * 0x01000000u;
    for (int i = 0; i < 8; i++) expected[i] = rgba(40 + (unsigned)i, 0, 0, 0);
    format_case(GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, r32, p_uint, 1.0f / 16777216, -200, expected, 0, __LINE__);
    for (int i = 0; i < 8; i++) {
        uint32_t v = words[i];
        expected[i] = rgba(byte_of((v & 1023) * 0.25 / 255), byte_of(((v >> 10) & 1023) * 0.25 / 255), byte_of(((v >> 20) & 1023) * 0.25 / 255),
            byte_of((v >> 30) * 0.25 / 255));
    }
    format_case(GL_RGB10_A2UI, GL_RGBA_INTEGER, GL_UNSIGNED_INT_2_10_10_10_REV, words, p_uint, 0.25f, 0, expected, 1, __LINE__);
    // Depths read by a float sampler: (d, 0, 0, 1).
    uint16_t d16[8] = {0x4000, 0xC000, 0x4000, 0xC000, 0, 0xFFFF, 0x2000, 0xE000};
    for (int i = 0; i < 8; i++) expected[i] = rgba(byte_of(d16[i] / 65535.0), 0, 0, 255);
    format_case(GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, d16, p_float, 1, 0, expected, 0, __LINE__);
    uint32_t d32[8];
    for (int i = 0; i < 8; i++) d32[i] = (uint32_t)d16[i] << 16;
    format_case(GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, d32, p_float, 1, 0, expected, 0, __LINE__);
    float dfloat[8];
    for (int i = 0; i < 8; i++) dfloat[i] = (float)(d16[i] / 65535.0);
    format_case(GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, dfloat, p_float, 1, 0, expected, 0, __LINE__);
    uint32_t d24s8[8];
    for (int i = 0; i < 8; i++) d24s8[i] = ((uint32_t)d16[i] << 16) | (uint32_t)i;
    format_case(GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, d24s8, p_float, 1, 0, expected, 1, __LINE__);
    uint32_t d32s8[16];
    for (int i = 0; i < 8; i++) { memcpy(&d32s8[2 * i], &dfloat[i], 4); d32s8[2 * i + 1] = (uint32_t)i; }
    format_case(GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, d32s8, p_float, 1, 0, expected, 0, __LINE__);
    // A shadow sampler: each texel's depth against 0.5 (LEQUAL: the reference at or below the depth reads 1).
    GLuint t = texture_2d();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, 4, 2, 0, GL_DEPTH_COMPONENT, GL_FLOAT, dfloat);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glUseProgram(p_shadow);
    glUniform1i(glGetUniformLocation(p_shadow, "t"), 0);
    glUniform2f(glGetUniformLocation(p_shadow, "size"), 4, 2);
    glUniform1f(glGetUniformLocation(p_shadow, "ref"), 0.5f);
    for (int i = 0; i < 8; i++) { unsigned v = 0.5 <= dfloat[i] ? 255 : 0; expected[i] = rgba(v, v, v, v); }
    check(4, 2, expected, 0, __LINE__);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_GREATER);
    for (int i = 0; i < 8; i++) { unsigned v = 0.5 > dfloat[i] ? 255 : 0; expected[i] = rgba(v, v, v, v); }
    check(4, 2, expected, 0, __LINE__);
    glDeleteTextures(1, &t);
    NO_ERROR();
}

static void parameters(void) {
    uint32_t expected[16];
    // Swizzles: (b, 0, 1, r).
    uint8_t texel[32];
    for (int i = 0; i < 32; i++) texel[i] = (uint8_t)(i * 29 + 5);
    GLuint t = texture_2d();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, GL_ZERO);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_ONE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_RED);
    use_fetch(p_float, 1, 0);
    for (int i = 0; i < 8; i++) expected[i] = rgba(texel[4 * i + 2], 0, 255, texel[4 * i]);
    check(4, 2, expected, 0, __LINE__);
    GLint value = 0;
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, &value); EXPECT(value == GL_RED);
    glDeleteTextures(1, &t);

    // Levels of three colors; base and maximum levels and LOD clamps chosen among them (textureLod at texel centers).
    const uint32_t level_colors[3] = {rgba(200, 10, 10, 255), rgba(10, 200, 10, 255), rgba(10, 10, 200, 255)};
    uint32_t pixels[16];
    t = texture_2d();
    for (int level = 0; level < 3; level++) {
        int size = 4 >> level;
        for (int i = 0; i < 16; i++) pixels[i] = level_colors[level];
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glUseProgram(p_lod);
    glUniform1i(glGetUniformLocation(p_lod, "t"), 0);
    glUniform2f(glGetUniformLocation(p_lod, "size"), 4, 4);
    glUniform2f(glGetUniformLocation(p_lod, "shift"), 0, 0);
    GLint lod = glGetUniformLocation(p_lod, "lod");
    glUniform1f(lod, 0);
    for (int i = 0; i < 16; i++) expected[i] = level_colors[0];
    check(4, 4, expected, 0, __LINE__);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 1);
    for (int i = 0; i < 16; i++) expected[i] = level_colors[1];
    check(4, 4, expected, 0, __LINE__);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1);
    glUniform1f(lod, 5);
    check(4, 4, expected, 0, __LINE__);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1000);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_LOD, 2);
    glUniform1f(lod, 0);
    for (int i = 0; i < 16; i++) expected[i] = level_colors[2];
    check(4, 4, expected, 0, __LINE__);
    GLfloat real = 0;
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MIN_LOD, &real); EXPECT(real == 2);
    glDeleteTextures(1, &t);

    // A base level above an undefined level 0: complete from it; then level 0 defined and the base moved back.
    t = texture_2d();
    for (int level = 1; level < 3; level++) {
        int size = 4 >> level;
        for (int i = 0; i < 16; i++) pixels[i] = level_colors[level];
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 1);
    for (int i = 0; i < 16; i++) expected[i] = level_colors[1];
    check(4, 4, expected, 0, __LINE__);
    for (int i = 0; i < 16; i++) pixels[i] = level_colors[0];
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    for (int i = 0; i < 16; i++) expected[i] = level_colors[0];
    check(4, 4, expected, 0, __LINE__);
    glUniform1f(lod, 1);
    for (int i = 0; i < 16; i++) expected[i] = level_colors[1];
    check(4, 4, expected, 0, __LINE__);
    // glGenerateMipmap from base level 1: level 2 its average, the same color.
    for (int i = 0; i < 4; i++) pixels[i] = rgba(120, 60, 30, 255);
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 1);
    glGenerateMipmap(GL_TEXTURE_2D);
    NO_ERROR();
    glUniform1f(lod, 1);
    for (int i = 0; i < 16; i++) expected[i] = rgba(120, 60, 30, 255);
    check(4, 4, expected, 0, __LINE__);
    glDeleteTextures(1, &t);

    // Sampler objects: the texture repeats, the sampler clamps; unbound, the texture's own again.
    t = texture_2d();
    const uint32_t two[2] = {rgba(255, 0, 0, 255), rgba(0, 255, 0, 255)};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, two);
    glUniform1f(lod, 0);
    glUniform2f(glGetUniformLocation(p_lod, "size"), 2, 1);
    glUniform2f(glGetUniformLocation(p_lod, "shift"), 1, 0);
    // Pixels at x + 0.5 read u = (x + 0.5) / 2 + 1: repeating, texel x; clamped, the last texel.
    expected[0] = two[0]; expected[1] = two[1];
    check(2, 1, expected, 0, __LINE__);
    GLuint sampler = 0;
    glGenSamplers(1, &sampler);
    EXPECT(glIsSampler(sampler));
    glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindSampler(0, sampler);
    glGetIntegerv(GL_SAMPLER_BINDING, &value); EXPECT(value == (GLint)sampler);
    expected[0] = two[1]; expected[1] = two[1];
    check(2, 1, expected, 0, __LINE__);
    glGetSamplerParameteriv(sampler, GL_TEXTURE_WRAP_S, &value); EXPECT(value == GL_CLAMP_TO_EDGE);
    glSamplerParameteri(sampler, GL_TEXTURE_BASE_LEVEL, 1);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glBindSampler(0, 0);
    expected[0] = two[0]; expected[1] = two[1];
    check(2, 1, expected, 0, __LINE__);
    glBindSampler(0, sampler);
    glDeleteSamplers(1, &sampler);
    glGetIntegerv(GL_SAMPLER_BINDING, &value); EXPECT(value == 0);
    glBindSampler(0, 777);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glDeleteTextures(1, &t);
    NO_ERROR();
}

static void storage_and_unpack(void) {
    uint32_t expected[16];
    // glTexStorage2D: immutable, its levels blank until written.
    uint8_t texel[64];
    for (int i = 0; i < 64; i++) texel[i] = (uint8_t)(i * 13 + 7);
    GLuint t = texture_2d();
    glTexStorage2D(GL_TEXTURE_2D, 3, GL_RGBA8, 4, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    use_fetch(p_float, 1, 0);
    for (int i = 0; i < 16; i++) expected[i] = rgba(texel[4 * i], texel[4 * i + 1], texel[4 * i + 2], texel[4 * i + 3]);
    check(4, 4, expected, 0, __LINE__);
    GLint value = 0;
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_IMMUTABLE_FORMAT, &value); EXPECT(value == 1);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_IMMUTABLE_LEVELS, &value); EXPECT(value == 3);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glDeleteTextures(1, &t);
    t = texture_2d();
    glTexStorage2D(GL_TEXTURE_2D, 4, GL_RGBA8, 4, 4);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA, 4, 4);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glDeleteTextures(1, &t);

    // The unpack state: rows of 4 pixels, 1 row and 1 pixel skipped, a 2x2 rectangle.
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 4);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 1);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 1);
    t = texture_2d();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++) {
            const uint8_t *p = texel + 4 * ((y + 1) * 4 + x + 1);
            expected[y * 2 + x] = rgba(p[0], p[1], p[2], p[3]);
        }
    check(2, 2, expected, 0, __LINE__);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &value); EXPECT(value == 4);
    // From a pixel unpack buffer at byte 16 (the same rectangle, one pixel further).
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer);
    glBufferData(GL_PIXEL_UNPACK_BUFFER, sizeof texel, texel, GL_STATIC_DRAW);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, (const void *)4);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++) {
            const uint8_t *p = texel + 4 + 4 * ((y + 1) * 4 + x + 1);
            expected[y * 2 + x] = rgba(p[0], p[1], p[2], p[3]);
        }
    check(2, 2, expected, 0, __LINE__);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &value); EXPECT(value == (GLint)buffer);
    // Past the buffer's end, and an offset off the type's size.
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, (const void *)40);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_HALF_FLOAT, (const void *)1);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glDeleteTextures(1, &t);

    // A cube of half floats in immutable storage, each face its color.
    GLuint cube = 0;
    glGenTextures(1, &cube);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
    glTexStorage2D(GL_TEXTURE_CUBE_MAP, 1, GL_RGBA16F, 2, 2);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (int f = 0; f < 6; f++) {
        uint16_t face[16];
        static const float alphas[6] = {1.0f, 0.875f, 0.75f, 0.625f, 0.375f, 0.25f};
        const float colors[4] = {f & 1 ? 0.25f : 0.75f, f & 2 ? 0.25f : 0.75f, f & 4 ? 0.25f : 0.75f, alphas[f]};
        for (int i = 0; i < 16; i++) face[i] = half_of(colors[i % 4]);
        glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)f, 0, 0, 0, 2, 2, GL_RGBA, GL_HALF_FLOAT, face);
        expected[f] = rgba(byte_of(colors[0]), byte_of(colors[1]), byte_of(colors[2]), byte_of(colors[3]));
    }
    glUseProgram(p_cube);
    glUniform1i(glGetUniformLocation(p_cube, "t"), 0);
    check(6, 1, expected, 0, __LINE__);
    glDeleteTextures(1, &cube);
    NO_ERROR();
}

static void completeness_and_errors(void) {
    uint32_t expected[8];
    // An integer texture under the default (linear) filters is incomplete: (0, 0, 0, 1).
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    uint8_t bytes[32];
    memset(bytes, 200, sizeof bytes);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, 4, 2, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, bytes);
    use_fetch(p_uint, 1, 0);
    for (int i = 0; i < 8; i++) expected[i] = rgba(0, 0, 0, 1);
    check(4, 2, expected, 0, __LINE__);
    // Nearest: complete.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (int i = 0; i < 8; i++) expected[i] = rgba(200, 200, 200, 200);
    check(4, 2, expected, 0, __LINE__);
    // Integer formats make no mipmaps; two sampler types on one unit draw nothing.
    glGenerateMipmap(GL_TEXTURE_2D);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    GLuint mixed = program_of(quad_vertex, mixed_float);
    glUseProgram(mixed);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    // Uploads: a type the internal format does not take, an unknown internal format, an unknown type.
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_FLOAT, bytes);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, 0x1234, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, 0x1234, bytes);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_RGBA);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, -1);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    // ES has no LOD bias parameter.
    glTexParameterf(GL_TEXTURE_2D, 0x8501, 1.0f);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glDeleteTextures(1, &t);
    NO_ERROR();
}

static void setup_quad(void) {
    static const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint vertex_array = 0, buffer = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
}

static const char *core_vertex =
    "#version 330 core\n"
    "in vec2 corner;\n"
    "void main() { gl_Position = vec4(corner, 0.0, 1.0); }\n";
static const char *core_linear =
    "#version 330 core\n"
    "uniform sampler2D t;\n"
    "out vec4 color;\n"
    "void main() { color = texture(t, vec2(0.5, 0.5)); }\n";

// An R32F texture of (0, 1, 1, 0) filtered linearly at its center (between its two texels of 1) reads 1 in core, and in
// ES (unfilterable there, so incomplete) (0, 0, 0, 1).
static void linear_float(GLuint p, int core) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    const float values[4] = {0, 1, 1, 0};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 4, 1, 0, GL_RED, GL_FLOAT, values);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glUseProgram(p);
    uint32_t expected[1] = {core ? rgba(255, 0, 0, 255) : rgba(0, 0, 0, 255)};
    check(1, 1, expected, 0, __LINE__);
    glDeleteTextures(1, &t);
    NO_ERROR();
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

    // ES 2.0 refuses ES 3.0's formats, targets and commands.
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext old = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(old != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, old));
    uint8_t texel[4] = {1, 2, 3, 4};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glBindTexture(GL_TEXTURE_3D, 0);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_FLOAT, texel);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 4);
    EXPECT(glGetError() == GL_INVALID_ENUM);

    const EGLint es3_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    setup_quad();
    p_float = program_of(quad_vertex, fetch_float);
    p_int = program_of(quad_vertex, fetch_int);
    p_uint = program_of(quad_vertex, fetch_uint);
    p_lod = program_of(quad_vertex, lod_float);
    p_shadow = program_of(quad_vertex, shadow_float);
    p_cube = program_of(quad_vertex, cube_float);
    formats();
    parameters();
    storage_and_unpack();
    completeness_and_errors();
    linear_float(program_of(quad_vertex,
        "#version 300 es\nprecision highp float;\nuniform highp sampler2D t;\nout vec4 color;\nvoid main() { color = texture(t, vec2(0.5, 0.5)); }\n"), 0);

    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
    setup_quad();
    linear_float(program_of(core_vertex, core_linear), 1);

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_texture_formats: ok");
    return 0;
}
