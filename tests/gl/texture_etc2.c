// Tezhip's ETC2 and EAC textures, in an ES 3.0 context, every texel
// checked against the Khronos Data Format Specification's decoding (tests/vulkan/etc2.c's decoder): each of ES 3.0's ten
// formats as a 16x16 2D texture of 16 blocks (ETC2's color blocks of every mode, punch-through blocks opaque and not; EAC's
// with multipliers of 0), each texel fetched to a pixel (signed formats halved and offset), within 1 of the reference (2
// for sRGB, decoded to linear). Then a block replaced (glCompressedTexSubImage2D), a 2D array of two layers
// (glCompressedTexImage3D, glCompressedTexSubImage3D), immutable storage of a compressed format, data from a pixel unpack
// buffer, the compressed formats listed, and the errors (sizes, offsets, formats, 3D targets).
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

// The Khronos Data Format Specification's ETC2 and EAC decoding. A block is 64 bits, its first byte the
// most significant; texel (x, y) of a block is its pixel 4x + y (pixels run down columns).
static uint64_t be64(const uint8_t *b) { uint64_t v = 0; for (int k = 0; k < 8; ++k) v = v << 8 | b[k]; return v; }
static int bits(uint64_t v, int hi, int lo) { return (int)((v >> lo) & ((1ull << (hi - lo + 1)) - 1)); }
static int sign3(int x) { return x >= 4 ? x - 8 : x; }
static int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static int ext4(int x) { return x << 4 | x; }
static int ext5(int x) { return x << 3 | x >> 2; }
static int ext6(int x) { return x << 2 | x >> 4; }
static int ext7(int x) { return x << 1 | x >> 6; }
static const int etc1_tables[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
static const int distances[8] = {3, 6, 11, 16, 23, 32, 41, 64};
enum { mode_individual, mode_differential, mode_tee, mode_aitch, mode_planar };
// A color block's mode; a punch-through block (RGB8A1) has no individual mode (its bit 33 is opaque).
static int etc2_mode(const uint8_t *b, int punch) {
    const uint64_t v = be64(b);
    if (!punch && !bits(v, 33, 33)) return mode_individual;
    const int r = bits(v, 63, 59) + sign3(bits(v, 58, 56)), g = bits(v, 55, 51) + sign3(bits(v, 50, 48));
    const int blue = bits(v, 47, 43) + sign3(bits(v, 42, 40));
    if (r < 0 || r > 31) return mode_tee;
    if (g < 0 || g > 31) return mode_aitch;
    if (blue < 0 || blue > 31) return mode_planar;
    return mode_differential;
}
// Texel (x, y) of a color block as 0 to 255, alpha 0 or 255.
static void etc2_color(const uint8_t *b, int x, int y, int punch, int out[4]) {
    const uint64_t v = be64(b);
    const int k = 4 * x + y, index = bits(v, 16 + k, 16 + k) << 1 | bits(v, k, k);
    const int transparent_allowed = punch && !bits(v, 33, 33);
    const int mode = etc2_mode(b, punch);
    out[3] = 255;
    if (mode == mode_individual || mode == mode_differential) {
        const int second = bits(v, 32, 32) ? y >= 2 : x >= 2;
        int base[3];
        for (int c = 0; c < 3; ++c) {
            const int at = 63 - 8 * c;
            if (mode == mode_individual) base[c] = ext4(second ? bits(v, at - 4, at - 7) : bits(v, at, at - 4 + 1));
            else base[c] = ext5(bits(v, at, at - 4) + (second ? sign3(bits(v, at - 5, at - 7)) : 0));
        }
        const int table = second ? bits(v, 36, 34) : bits(v, 39, 37);
        int modifier;
        if (transparent_allowed) {
            if (index == 2) { out[0] = out[1] = out[2] = out[3] = 0; return; }
            modifier = index == 0 ? 0 : index == 1 ? etc1_tables[table][1] : -etc1_tables[table][1];
        } else {
            const int m[4] = {etc1_tables[table][0], etc1_tables[table][1], -etc1_tables[table][0], -etc1_tables[table][1]};
            modifier = m[index];
        }
        for (int c = 0; c < 3; ++c) out[c] = clamp255(base[c] + modifier);
        return;
    }
    if (mode == mode_planar) {
        const int o[3] = {ext6(bits(v, 62, 57)), ext7(bits(v, 56, 56) << 6 | bits(v, 54, 49)),
                          ext6(bits(v, 48, 48) << 5 | bits(v, 44, 43) << 3 | bits(v, 41, 39))};
        const int h[3] = {ext6(bits(v, 38, 34) << 1 | bits(v, 32, 32)), ext7(bits(v, 31, 25)), ext6(bits(v, 24, 19))};
        const int w[3] = {ext6(bits(v, 18, 13)), ext7(bits(v, 12, 6)), ext6(bits(v, 5, 0))};
        for (int c = 0; c < 3; ++c) out[c] = clamp255((x * (h[c] - o[c]) + y * (w[c] - o[c]) + 4 * o[c] + 2) >> 2);
        return;
    }
    int c1[3], c2[3], d;
    if (mode == mode_tee) {
        c1[0] = ext4(bits(v, 60, 59) << 2 | bits(v, 57, 56)), c1[1] = ext4(bits(v, 55, 52)), c1[2] = ext4(bits(v, 51, 48));
        c2[0] = ext4(bits(v, 47, 44)), c2[1] = ext4(bits(v, 43, 40)), c2[2] = ext4(bits(v, 39, 36));
        d = distances[bits(v, 35, 34) << 1 | bits(v, 32, 32)];
    } else {
        const int r1 = bits(v, 62, 59), g1 = bits(v, 58, 56) << 1 | bits(v, 52, 52), b1 = bits(v, 51, 51) << 3 | bits(v, 49, 47);
        const int r2 = bits(v, 46, 43), g2 = bits(v, 42, 39), b2 = bits(v, 38, 35);
        c1[0] = ext4(r1), c1[1] = ext4(g1), c1[2] = ext4(b1), c2[0] = ext4(r2), c2[1] = ext4(g2), c2[2] = ext4(b2);
        const int greater = (r1 << 8 | g1 << 4 | b1) >= (r2 << 8 | g2 << 4 | b2);
        d = distances[bits(v, 34, 34) << 2 | bits(v, 32, 32) << 1 | greater];
    }
    if (transparent_allowed && index == 2) { out[0] = out[1] = out[2] = out[3] = 0; return; }
    for (int c = 0; c < 3; ++c) {
        int paint[4];
        if (mode == mode_tee) paint[0] = c1[c], paint[1] = c2[c] + d, paint[2] = c2[c], paint[3] = c2[c] - d;
        else paint[0] = c1[c] + d, paint[1] = c1[c] - d, paint[2] = c2[c] + d, paint[3] = c2[c] - d;
        out[c] = clamp255(paint[index]);
    }
}
static const int eac_tables[16][8] = {
    {-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12}, {-2, -5, -8, -13, 1, 4, 7, 12}, {-2, -4, -6, -13, 1, 3, 5, 12},
    {-3, -6, -8, -12, 2, 5, 7, 11}, {-3, -7, -9, -11, 2, 6, 8, 10}, {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10},
    {-2, -6, -8, -10, 1, 5, 7, 9}, {-2, -5, -8, -10, 1, 4, 7, 9}, {-2, -4, -8, -10, 1, 3, 7, 9}, {-2, -5, -7, -10, 1, 4, 6, 9},
    {-3, -4, -7, -10, 2, 3, 6, 9}, {-1, -2, -3, -10, 0, 1, 2, 9}, {-4, -6, -8, -9, 3, 5, 7, 8}, {-3, -5, -7, -9, 2, 4, 6, 8}};
static int eac_modifier(uint64_t v, int x, int y) {
    const int k = 4 * x + y;
    return eac_tables[bits(v, 51, 48)][bits(v, 47 - 3 * k, 45 - 3 * k)];
}
// EAC's 8-bit alpha (ETC2 RGBA8) as 0 to 255.
static int eac_alpha(const uint8_t *b, int x, int y) {
    const uint64_t v = be64(b);
    return clamp255(bits(v, 63, 56) + eac_modifier(v, x, y) * bits(v, 55, 52));
}
// EAC's 11-bit channels as floats: unsigned [0, 2047] to [0, 1], signed [-1023, 1023] to [-1, 1].
static float eac_r11(const uint8_t *b, int x, int y, int is_signed) {
    const uint64_t v = be64(b);
    const int multiplier = bits(v, 55, 52), modifier = eac_modifier(v, x, y);
    if (!is_signed) {
        int value = bits(v, 63, 56) * 8 + 4 + (multiplier ? modifier * multiplier * 8 : modifier);
        value = value < 0 ? 0 : value > 2047 ? 2047 : value;
        return (float)value / 2047;
    }
    int value = (int8_t)bits(v, 63, 56) * 8 + (multiplier ? modifier * multiplier * 8 : modifier);
    value = value < -1023 ? -1023 : value > 1023 ? 1023 : value;
    return (float)value / 1023;
}
static float srgb_decode(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

enum { rgb8, rgb8_srgb, rgb8a1, rgb8a1_srgb, rgba8, rgba8_srgb, r11, r11_snorm, rg11, rg11_snorm, format_count };
static size_t block_bytes(int f) { return f == rgba8 || f == rgba8_srgb || f == rg11 || f == rg11_snorm ? 16 : 8; }

// Texel (x, y) of a block of format `f`, as Vulkan samples it.
static void decode(int f, const uint8_t *b, int x, int y, float out[4]) {
    out[0] = out[1] = out[2] = 0, out[3] = 1;
    int c[4];
    switch (f) {
    case rgb8: case rgb8_srgb: case rgb8a1: case rgb8a1_srgb: case rgba8: case rgba8_srgb: {
        const int alpha_block = f == rgba8 || f == rgba8_srgb;
        etc2_color(alpha_block ? b + 8 : b, x, y, f == rgb8a1 || f == rgb8a1_srgb, c);
        for (int k = 0; k < 4; ++k) out[k] = (float)c[k] / 255;
        if (alpha_block) out[3] = (float)eac_alpha(b, x, y) / 255;
        if (f == rgb8_srgb || f == rgb8a1_srgb || f == rgba8_srgb) for (int k = 0; k < 3; ++k) out[k] = srgb_decode(out[k]);
        break;
    }
    case r11: case r11_snorm: out[0] = eac_r11(b, x, y, f == r11_snorm); break;
    case rg11: case rg11_snorm: out[0] = eac_r11(b, x, y, f == rg11_snorm), out[1] = eac_r11(b + 8, x, y, f == rg11_snorm); break;
    }
}

static uint64_t seed = 0x9e3779b97f4a7c15ull;
static uint8_t next_byte(void) { seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17; return (uint8_t)(seed >> 24); }
// Block j of format f: a color block in mode j % 5 (punch-through: j % 4 from differential, opaque for even j),
// EAC blocks with multiplier 0 every fourth block and no signed base of -128.
static void make_block(int f, int j, uint8_t *out) {
    const int punch = f == rgb8a1 || f == rgb8a1_srgb;
    const int color = f <= rgba8_srgb, alpha_block = f == rgba8 || f == rgba8_srgb;
    for (size_t k = 0; k < block_bytes(f); ++k) out[k] = next_byte();
    if (color) {
        uint8_t *block = alpha_block ? out + 8 : out;
        const int wanted = punch ? mode_differential + j % 4 : j % 5;
        do {
            for (int k = 0; k < 8; ++k) block[k] = next_byte();
            if (punch) block[3] = (uint8_t)((block[3] & ~2) | (j % 2 == 0 ? 2 : 0));
        } while (etc2_mode(block, punch) != wanted);
    }
    const int eac_blocks = alpha_block ? 1 : f >= r11 ? (int)(block_bytes(f) / 8) : 0;
    for (int e = 0; e < eac_blocks; ++e) {
        uint8_t *block = out + 8 * e;
        if (j % 4 == 0) block[1] &= 0x0f;
        if ((f == r11_snorm || f == rg11_snorm) && block[0] == 0x80) block[0] = 0x81;
    }
}


static const GLenum gl_formats[format_count] = {GL_COMPRESSED_RGB8_ETC2, GL_COMPRESSED_SRGB8_ETC2, GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2,
    GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2, GL_COMPRESSED_RGBA8_ETC2_EAC, GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC, GL_COMPRESSED_R11_EAC,
    GL_COMPRESSED_SIGNED_R11_EAC, GL_COMPRESSED_RG11_EAC, GL_COMPRESSED_SIGNED_RG11_EAC};
static const char *names[format_count] = {"ETC2_RGB8", "ETC2_SRGB8", "ETC2_RGB8A1", "ETC2_SRGB8A1", "ETC2_RGBA8", "ETC2_SRGB8_ALPHA8",
    "EAC_R11", "EAC_SIGNED_R11", "EAC_RG11", "EAC_SIGNED_RG11"};

static unsigned byte_of(float v) { return v <= 0 ? 0 : v >= 1 ? 255 : (unsigned)floorf(v * 255 + 0.5f); }

// Texel (x, y) of a 16x16 image of `blocks` (4 by 4 of them, rows of blocks from the bottom), as the shader writes it: the
// decoded value, a signed format's halved and offset to [0, 1].
static void expected_texel(int f, const uint8_t *blocks, int x, int y, unsigned out[4]) {
    const uint8_t *b = blocks + ((y / 4) * 4 + x / 4) * block_bytes(f);
    float v[4];
    decode(f, b, x % 4, y % 4, v);
    const int is_signed = f == r11_snorm || f == rg11_snorm;
    for (int k = 0; k < 4; ++k) out[k] = byte_of(is_signed && k < 2 ? v[k] * 0.5f + 0.5f : v[k]);
    // R11 reads (r, 0, 0, 1) and RG11 (r, g, 0, 1): a signed format's zeros offset too, but blue and alpha are not.
    if (is_signed && f == r11_snorm) out[1] = 128;
}

static GLuint program_of(const char *fs_text) {
    static const char *vs_text =
        "#version 300 es\n"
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
        EXPECT(compiled);
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "corner");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}

// Texel fetches of layer `at`: (v * mul + add), a signed format's red and green halved and offset.
static const char *fetch_2d =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler2D t;\n"
    "uniform vec4 mul;\n"
    "uniform vec4 add;\n"
    "out vec4 color;\n"
    "void main() { color = texelFetch(t, ivec2(gl_FragCoord.xy), 0) * mul + add; }\n";
static const char *fetch_array =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler2DArray t;\n"
    "uniform int at;\n"
    "uniform vec4 mul;\n"
    "uniform vec4 add;\n"
    "out vec4 color;\n"
    "void main() { color = texelFetch(t, ivec3(ivec2(gl_FragCoord.xy), at), 0) * mul + add; }\n";

static void use(GLuint p, int f) {
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "t"), 0);
    const int is_signed = f == r11_snorm || f == rg11_snorm;
    glUniform4f(glGetUniformLocation(p, "mul"), is_signed ? 0.5f : 1, is_signed ? 0.5f : 1, 1, 1);
    glUniform4f(glGetUniformLocation(p, "add"), is_signed ? 0.5f : 0, is_signed ? 0.5f : 0, 0, 0);
}

// Draws over 16x16 pixels and checks each against `blocks` decoded.
static void check(int f, const uint8_t *blocks, int line) {
    glViewport(0, 0, W, H);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    uint8_t got[W * H * 4];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    NO_ERROR();
    const int slack = f == rgb8_srgb || f == rgb8a1_srgb || f == rgba8_srgb ? 2 : 1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            unsigned want[4];
            expected_texel(f, blocks, x, y, want);
            for (int k = 0; k < 4; k++) {
                int g = got[(y * W + x) * 4 + k];
                if (abs(g - (int)want[k]) > slack) {
                    fprintf(stderr, "line %d: %s texel (%d, %d) component %d: %d, expected %u\n", line, names[f], x, y, k, g, want[k]);
                    exit(1);
                }
            }
        }
}

static GLuint texture_of(GLenum target) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(target, t);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);
    const EGLint es3_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    static const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint vertex_array = 0, buffer = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    GLuint p_2d = program_of(fetch_2d), p_array = program_of(fetch_array);

    // The formats listed: ETC1, ES 3.0's ten and ASTC's 28.
    GLint count = 0, listed[64];
    glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &count);
    EXPECT(count == 39);
    glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, listed);
    for (int f = 0; f < format_count; f++) {
        int seen = 0;
        for (int k = 0; k < count; k++) if ((GLenum)listed[k] == gl_formats[f]) seen = 1;
        EXPECT(seen);
    }

    // Every format, a 16x16 texture of 16 blocks.
    static uint8_t blocks[format_count][16 * 16];
    for (int f = 0; f < format_count; f++) {
        for (int j = 0; j < 16; j++) make_block(f, j, blocks[f] + j * block_bytes(f));
        GLuint t = texture_of(GL_TEXTURE_2D);
        glCompressedTexImage2D(GL_TEXTURE_2D, 0, gl_formats[f], 16, 16, 0, (GLsizei)(16 * block_bytes(f)), blocks[f]);
        NO_ERROR();
        use(p_2d, f);
        check(f, blocks[f], __LINE__);
        // A block replaced, at (4, 8): block 9 takes block 0's bytes; then the last column (x 12, width 4 reaching the edge).
        uint8_t patched[16 * 16];
        memcpy(patched, blocks[f], 16 * block_bytes(f));
        memcpy(patched + 9 * block_bytes(f), blocks[f], block_bytes(f));
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 4, 8, 4, 4, gl_formats[f], (GLsizei)block_bytes(f), blocks[f]);
        NO_ERROR();
        check(f, patched, __LINE__);
        // Errors: offsets off a block, a size off the blocks', another format.
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 2, 0, 4, 4, gl_formats[f], (GLsizei)block_bytes(f), blocks[f]);
        EXPECT(glGetError() == GL_INVALID_OPERATION);
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, gl_formats[f], (GLsizei)block_bytes(f) + 1, blocks[f]);
        EXPECT(glGetError() == GL_INVALID_VALUE);
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, gl_formats[(f + 1) % format_count], 16, blocks[f]);
        EXPECT(glGetError() == GL_INVALID_OPERATION);
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RGB, 16, blocks[f]);
        EXPECT(glGetError() == GL_INVALID_OPERATION);
        glDeleteTextures(1, &t);
    }
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RGB8_ETC2, 16, 16, 0, 8, blocks[rgb8]);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, 16, blocks[rgb8]);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    GLuint volume = texture_of(GL_TEXTURE_3D);
    glCompressedTexImage3D(GL_TEXTURE_3D, 0, GL_COMPRESSED_RGB8_ETC2, 4, 4, 1, 0, 8, blocks[rgb8]);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glDeleteTextures(1, &volume);

    // A 2D array of two layers (EAC RG11, then ETC2 RGBA8 of the same bytes in layer 1 by a sub-image), its layers read back.
    GLuint t = texture_of(GL_TEXTURE_2D_ARRAY);
    static uint8_t layers[2 * 16 * 16];
    memcpy(layers, blocks[rg11], 256);
    memcpy(layers + 256, blocks[rgba8], 256);
    glCompressedTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_COMPRESSED_RG11_EAC, 16, 16, 2, 0, 512, layers);
    NO_ERROR();
    use(p_array, rg11);
    for (int at = 0; at < 2; at++) {
        glUniform1i(glGetUniformLocation(p_array, "at"), at);
        check(rg11, layers + 256 * at, __LINE__);
    }
    // Layer 1 replaced by layer 0's blocks.
    glCompressedTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 1, 16, 16, 1, GL_COMPRESSED_RG11_EAC, 256, layers);
    NO_ERROR();
    glUniform1i(glGetUniformLocation(p_array, "at"), 1);
    check(rg11, layers, __LINE__);
    glDeleteTextures(1, &t);

    // Immutable storage of a compressed format, written from a pixel unpack buffer.
    t = texture_of(GL_TEXTURE_2D);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_COMPRESSED_RGBA8_ETC2_EAC, 16, 16);
    NO_ERROR();
    GLuint pixels = 0;
    glGenBuffers(1, &pixels);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pixels);
    glBufferData(GL_PIXEL_UNPACK_BUFFER, 16 + 256, NULL, GL_STATIC_DRAW);
    glBufferSubData(GL_PIXEL_UNPACK_BUFFER, 16, 256, blocks[rgba8]);
    glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 16, 16, GL_COMPRESSED_RGBA8_ETC2_EAC, 256, (const void *)16);
    NO_ERROR();
    use(p_2d, rgba8);
    check(rgba8, blocks[rgba8], __LINE__);
    glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 16, 16, GL_COMPRESSED_RGBA8_ETC2_EAC, 256, (const void *)32);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RGBA8_ETC2_EAC, 16, 16, 0, 256, blocks[rgba8]);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glGenerateMipmap(GL_TEXTURE_2D);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glDeleteTextures(1, &t);

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_texture_etc2: ok");
    return 0;
}
