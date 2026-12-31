// ES 3.2's features offered to ES 3.1 contexts by their extensions, every pixel checked:
// - glCopyImageSubData: between 2D, array, 3D and cube textures and renderbuffers, of one format and of formats of one texel
//   size, blocks to and from texels of their size, partial last blocks, ranges of slices, RGB images' unstored alpha, and errors;
// - blend factors, equations, enables and masks a draw buffer (glBlendFunci and its kin), against the sums computed here, a
//   constant color one buffer alone reads, and the shared commands after them;
// - base-vertex draws; GL_KHR_robustness's bounded reads, state and reset status; the extension strings, each command by its extensions' names.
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
#define SIDE 16

#define COMMANDS(X) \
    X(PFNGLCOPYIMAGESUBDATAEXTPROC, glCopyImageSubData) X(PFNGLENABLEIEXTPROC, glEnablei) X(PFNGLDISABLEIEXTPROC, glDisablei) \
    X(PFNGLISENABLEDIEXTPROC, glIsEnabledi) X(PFNGLCOLORMASKIEXTPROC, glColorMaski) X(PFNGLBLENDFUNCIEXTPROC, glBlendFunci) \
    X(PFNGLBLENDFUNCSEPARATEIEXTPROC, glBlendFuncSeparatei) X(PFNGLBLENDEQUATIONIEXTPROC, glBlendEquationi) \
    X(PFNGLBLENDEQUATIONSEPARATEIEXTPROC, glBlendEquationSeparatei) X(PFNGLDRAWELEMENTSBASEVERTEXEXTPROC, glDrawElementsBaseVertex) \
    X(PFNGLDRAWRANGEELEMENTSBASEVERTEXEXTPROC, glDrawRangeElementsBaseVertex) \
    X(PFNGLDRAWELEMENTSINSTANCEDBASEVERTEXEXTPROC, glDrawElementsInstancedBaseVertex)
#define DECLARE(type, name) static type p_##name;
COMMANDS(DECLARE)

static GLuint program_of(const char *vertex, const char *fragment) {
    GLuint program = glCreateProgram();
    const char *texts[2] = {vertex, fragment};
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}

// A texture of `target` and one level, or two: every texel its own word (texel_of).
static uint32_t texel_of(unsigned seed, unsigned x, unsigned y, unsigned z) { return (seed + 1) * 0x01030507u + x * 0x00000d01u + y * 0x00110000u + z * 0x23000000u; }

static GLuint texture_of(GLenum target, GLenum format, GLenum client, GLenum type, int side, int depth, unsigned seed) {
    GLuint texture;
    uint32_t *texels = malloc((size_t)(side * side * (depth ? depth : 6)) * 4);
    int slices = target == GL_TEXTURE_CUBE_MAP ? 6 : depth;
    for (int z = 0, k = 0; z < slices; z++) for (int y = 0; y < side; y++) for (int x = 0; x < side; x++) texels[k++] = texel_of(seed, (unsigned)x, (unsigned)y, (unsigned)z);
    glGenTextures(1, &texture);
    glBindTexture(target, texture);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if (target == GL_TEXTURE_2D) glTexImage2D(target, 0, (GLint)format, side, side, 0, client, type, texels);
    else if (target == GL_TEXTURE_CUBE_MAP)
        for (int f = 0; f < 6; f++) glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)f, 0, (GLint)format, side, side, 0, client, type, texels + f * side * side);
    else glTexImage3D(target, 0, (GLint)format, side, side, depth, 0, client, type, texels);
    free(texels);
    NO_ERROR();
    return texture;
}

// One slice of a texture (or renderbuffer) as its texels' words.
static void words_of(GLenum target, GLuint name, int z, GLenum client, GLenum type, uint32_t *out) {
    GLuint fb;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
    if (target == GL_RENDERBUFFER) glFramebufferRenderbuffer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, name);
    else if (target == GL_TEXTURE_2D) glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, name, 0);
    else if (target == GL_TEXTURE_CUBE_MAP) glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)z, name, 0);
    else glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, name, 0, z);
    EXPECT(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    if (type == GL_UNSIGNED_INT) {
        uint32_t wide[SIDE * SIDE * 4];
        glReadPixels(0, 0, SIDE, SIDE, client, type, wide);
        for (int k = 0; k < SIDE * SIDE; k++) out[k] = wide[4 * k];
    } else glReadPixels(0, 0, SIDE, SIDE, client, type, out);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fb);
    NO_ERROR();
}

static void copies(void) {
    static const struct { GLenum target; int depth; } kinds[] = {{GL_TEXTURE_2D, 1}, {GL_TEXTURE_2D_ARRAY, 5}, {GL_TEXTURE_3D, 5}, {GL_TEXTURE_CUBE_MAP, 6}, {GL_RENDERBUFFER, 1}};
    uint32_t got[SIDE * SIDE];
    for (int from = 0; from < 4; from++)
        for (int to = 0; to < 5; to++) {
            // From RGBA8 to R32UI (the same bits), a box off both origins, as many slices as both have past the first.
            GLuint a = texture_of(kinds[from].target, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, SIDE, kinds[from].depth, 3), b;
            int most = kinds[from].depth < kinds[to].depth ? kinds[from].depth : kinds[to].depth, slices = most > 1 ? most - 1 : 1;
            int az = kinds[from].depth - slices, bz = kinds[to].depth - slices;
            if (kinds[to].target == GL_RENDERBUFFER) {
                glGenRenderbuffers(1, &b);
                glBindRenderbuffer(GL_RENDERBUFFER, b);
                glRenderbufferStorage(GL_RENDERBUFFER, GL_R32UI, SIDE, SIDE);
                GLuint all = texture_of(GL_TEXTURE_2D, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, SIDE, 1, 9);
                p_glCopyImageSubData(all, GL_TEXTURE_2D, 0, 0, 0, 0, b, GL_RENDERBUFFER, 0, 0, 0, 0, SIDE, SIDE, 1);
                glDeleteTextures(1, &all);
            } else b = texture_of(kinds[to].target, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, SIDE, kinds[to].depth, 9);
            p_glCopyImageSubData(a, kinds[from].target, 0, 2, 5, az, b, kinds[to].target, 0, 7, 1, bz, 9, 10, slices);
            NO_ERROR();
            glDeleteTextures(1, &a);
            for (int z = 0; z < kinds[to].depth; z++) {
                words_of(kinds[to].target, b, z, GL_RGBA_INTEGER, GL_UNSIGNED_INT, got);
                for (int y = 0; y < SIDE; y++) for (int x = 0; x < SIDE; x++) {
                    int in = x >= 7 && x < 16 && y >= 1 && y < 11 && z >= bz;
                    uint32_t wanted = in ? texel_of(3, (unsigned)(x - 5), (unsigned)(y + 4), (unsigned)(z - bz + az)) : texel_of(9, (unsigned)x, (unsigned)y, (unsigned)z);
                    if (got[y * SIDE + x] != wanted) {
                        fprintf(stderr, "copy %d to %d: (%d, %d, %d) is %08x, expected %08x\n", from, to, x, y, z, got[y * SIDE + x], wanted);
                        exit(1);
                    }
                }
            }
            if (kinds[to].target == GL_RENDERBUFFER) glDeleteRenderbuffers(1, &b); else glDeleteTextures(1, &b);
        }

    // Within one texture, a slice to another, and one level to the next.
    GLuint one = texture_of(GL_TEXTURE_2D_ARRAY, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, SIDE, 3, 1);
    p_glCopyImageSubData(one, GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, one, GL_TEXTURE_2D_ARRAY, 0, 0, 0, 2, SIDE, SIDE, 1);
    words_of(GL_TEXTURE_2D_ARRAY, one, 2, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (int k = 0; k < SIDE * SIDE; k++) EXPECT(got[k] == texel_of(1, (unsigned)(k % SIDE), (unsigned)(k / SIDE), 0));
    glDeleteTextures(1, &one);

    // Texels of 128 bits to ETC2's RGBA blocks and on to another image of them whose last blocks are partial (10 by 10), then
    // back to texels: the words are what went in.
    uint32_t blocks[3 * 3 * 4], back[4 * 4 * 4];
    for (int k = 0; k < 36; k++) blocks[k] = 0x10203041u * (unsigned)(k + 1);
    GLuint wide, whole, partial, wide2, fb;
    glGenTextures(1, &wide);
    glBindTexture(GL_TEXTURE_2D, wide);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32UI, 3, 3);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3, 3, GL_RGBA_INTEGER, GL_UNSIGNED_INT, blocks);
    glGenTextures(1, &whole);
    glBindTexture(GL_TEXTURE_2D, whole);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_COMPRESSED_RGBA8_ETC2_EAC, 12, 12);
    glGenTextures(1, &partial);
    glBindTexture(GL_TEXTURE_2D, partial);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_COMPRESSED_RGBA8_ETC2_EAC, 10, 10);
    glGenTextures(1, &wide2);
    glBindTexture(GL_TEXTURE_2D, wide2);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32UI, 3, 3);
    p_glCopyImageSubData(wide, GL_TEXTURE_2D, 0, 0, 0, 0, whole, GL_TEXTURE_2D, 0, 0, 0, 0, 3, 3, 1);
    NO_ERROR();
    p_glCopyImageSubData(whole, GL_TEXTURE_2D, 0, 0, 0, 0, partial, GL_TEXTURE_2D, 0, 0, 0, 0, 12, 12, 1);
    NO_ERROR();
    p_glCopyImageSubData(partial, GL_TEXTURE_2D, 0, 0, 0, 0, wide2, GL_TEXTURE_2D, 0, 0, 0, 0, 10, 10, 1);
    NO_ERROR();
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, wide2, 0);
    glReadPixels(0, 0, 3, 3, GL_RGBA_INTEGER, GL_UNSIGNED_INT, back);
    NO_ERROR();
    for (int k = 0; k < 36; k++) if (back[k] != blocks[k]) { fprintf(stderr, "block word %d is %08x, expected %08x\n", k, back[k], blocks[k]); exit(1); }

    // An unaligned block region, and one past the image.
    p_glCopyImageSubData(whole, GL_TEXTURE_2D, 0, 2, 0, 0, partial, GL_TEXTURE_2D, 0, 0, 0, 0, 4, 4, 1);
    ERROR_IS(GL_INVALID_VALUE);
    p_glCopyImageSubData(whole, GL_TEXTURE_2D, 0, 0, 0, 0, partial, GL_TEXTURE_2D, 0, 0, 0, 0, 6, 4, 1);
    ERROR_IS(GL_INVALID_VALUE);
    p_glCopyImageSubData(wide, GL_TEXTURE_2D, 0, 1, 0, 0, wide2, GL_TEXTURE_2D, 0, 0, 0, 0, 3, 1, 1);
    ERROR_IS(GL_INVALID_VALUE);
    p_glCopyImageSubData(wide, GL_TEXTURE_2D, 0, 0, 0, 0, wide2, GL_TEXTURE_2D, 0, 0, 0, 0, 1, 1, 2);
    ERROR_IS(GL_INVALID_VALUE);
    p_glCopyImageSubData(wide, GL_TEXTURE_2D, 3, 0, 0, 0, wide2, GL_TEXTURE_2D, 0, 0, 0, 0, 1, 1, 1);
    ERROR_IS(GL_INVALID_VALUE);
    p_glCopyImageSubData(9999, GL_TEXTURE_2D, 0, 0, 0, 0, wide2, GL_TEXTURE_2D, 0, 0, 0, 0, 1, 1, 1);
    ERROR_IS(GL_INVALID_VALUE);
    p_glCopyImageSubData(wide, GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, wide2, GL_TEXTURE_2D, 0, 0, 0, 0, 1, 1, 1);
    ERROR_IS(GL_INVALID_ENUM);
    p_glCopyImageSubData(wide, GL_TEXTURE_CUBE_MAP_POSITIVE_X, 0, 0, 0, 0, wide2, GL_TEXTURE_2D, 0, 0, 0, 0, 1, 1, 1);
    ERROR_IS(GL_INVALID_ENUM);
    GLuint small = texture_of(GL_TEXTURE_2D, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4, 1, 0), unfinished;
    p_glCopyImageSubData(wide, GL_TEXTURE_2D, 0, 0, 0, 0, small, GL_TEXTURE_2D, 0, 0, 0, 0, 1, 1, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    glGenTextures(1, &unfinished);
    glBindTexture(GL_TEXTURE_2D, unfinished);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);      // its mipmapped filter without its levels
    p_glCopyImageSubData(small, GL_TEXTURE_2D, 0, 0, 0, 0, unfinished, GL_TEXTURE_2D, 0, 0, 0, 0, 1, 1, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    glDeleteTextures(1, &small);
    glDeleteTextures(1, &unfinished);
    glDeleteTextures(1, &wide);
    glDeleteTextures(1, &wide2);
    glDeleteTextures(1, &whole);
    glDeleteTextures(1, &partial);

    // RGB8UI's texels in an RGB8 image: its alpha still reads 1, blitted to an image that keeps one too.
    uint8_t rgb[4 * 4 * 3];
    for (int k = 0; k < 48; k++) rgb[k] = (uint8_t)(5 * k + 3);
    GLuint integers, colors, rgba, fb2;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glGenTextures(1, &integers);
    glBindTexture(GL_TEXTURE_2D, integers);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGB8UI, 4, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RGB_INTEGER, GL_UNSIGNED_BYTE, rgb);
    glGenTextures(1, &colors);
    glBindTexture(GL_TEXTURE_2D, colors);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGB8, 4, 4);
    glGenTextures(1, &rgba);
    glBindTexture(GL_TEXTURE_2D, rgba);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);
    p_glCopyImageSubData(integers, GL_TEXTURE_2D, 0, 0, 0, 0, colors, GL_TEXTURE_2D, 0, 0, 0, 0, 4, 4, 1);
    NO_ERROR();
    p_glCopyImageSubData(colors, GL_TEXTURE_2D, 0, 0, 0, 0, rgba, GL_TEXTURE_2D, 0, 0, 0, 0, 4, 4, 1);
    ERROR_IS(GL_INVALID_OPERATION);       // 24-bit texels to 32-bit ones
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colors, 0);
    glGenFramebuffers(1, &fb2);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb2);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rgba, 0);
    glBlitFramebuffer(0, 0, 4, 4, 0, 0, 4, 4, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    uint8_t pixels[4 * 4 * 4];
    for (int pass = 0; pass < 2; pass++) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, pass ? fb2 : fb);
        glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        NO_ERROR();
        for (int k = 0; k < 16; k++) {
            for (int j = 0; j < 3; j++) SAME(pixels[4 * k + j], rgb[3 * k + j]);
            SAME(pixels[4 * k + 3], 255);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fb);
    glDeleteFramebuffers(1, &fb2);
    glDeleteTextures(1, &integers);
    glDeleteTextures(1, &colors);
    glDeleteTextures(1, &rgba);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    NO_ERROR();
}

#define TARGETS 4
static const float under[4] = {0.2f, 0.4f, 0.6f, 0.8f}, over[4] = {0.6f, 0.2f, 0.4f, 0.5f}, constant[4] = {0.25f, 0.5f, 0.75f, 1.0f};

static float factor(GLenum f, const float *s, const float *d, int k) {
    switch (f) {
        case GL_ZERO: return 0;
        case GL_ONE: return 1;
        case GL_SRC_ALPHA: return s[3];
        case GL_ONE_MINUS_SRC_ALPHA: return 1 - s[3];
        case GL_DST_COLOR: return d[k];
        case GL_CONSTANT_COLOR: return constant[k];
        default: EXPECT(!"a factor this test knows"); return 0;
    }
}

struct blend { GLenum factors[4], equations[2]; int enabled, mask; };

static void drawn_blends(int line, GLuint fb, const struct blend *blends) {
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    for (int i = 0; i < TARGETS; i++) p_glColorMaski((GLuint)i, 1, 1, 1, 1);
    for (int i = 0; i < TARGETS; i++) glClearBufferfv(GL_COLOR, i, under);
    for (int i = 0; i < TARGETS; i++) p_glColorMaski((GLuint)i, blends[i].mask & 1, blends[i].mask >> 1 & 1, blends[i].mask >> 2 & 1, blends[i].mask >> 3 & 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    NO_ERROR();
    for (int i = 0; i < TARGETS; i++) {
        uint8_t got[4];
        glReadBuffer(GL_COLOR_ATTACHMENT0 + (GLenum)i);
        glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
        for (int k = 0; k < 4; k++) {
            int a = k == 3;
            float s = over[k], d = under[k], fs = factor(blends[i].factors[2 * a], over, under, k), fd = factor(blends[i].factors[2 * a + 1], over, under, k), v = s;
            if (blends[i].enabled) switch (blends[i].equations[a]) {
                case GL_FUNC_ADD: v = s * fs + d * fd; break;
                case GL_FUNC_SUBTRACT: v = s * fs - d * fd; break;
                case GL_FUNC_REVERSE_SUBTRACT: v = d * fd - s * fs; break;
                case GL_MIN: v = s < d ? s : d; break;
                default: v = s > d ? s : d; break;
            }
            if (!(blends[i].mask >> k & 1)) v = d;
            v = v < 0 ? 0 : v > 1 ? 1 : v;
            int wanted = (int)(v * 255 + 0.5f), off = got[k] - wanted;
            if (off < -2 || off > 2) { fprintf(stderr, "line %d: buffer %d component %d is %d, expected %d\n", line, i, k, got[k], wanted); exit(1); }
        }
    }
    NO_ERROR();
}

static void blending(void) {
    GLuint program = program_of("#version 310 es\nvoid main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0, 0.0, 1.0); }\n",
        "#version 310 es\nprecision highp float;\nlayout(location = 0) out vec4 a;\nlayout(location = 1) out vec4 b;\nlayout(location = 2) out vec4 c;\n"
        "layout(location = 3) out vec4 d;\nvoid main() { a = b = c = d = vec4(0.6, 0.2, 0.4, 0.5); }\n");
    GLuint fb, textures[TARGETS], array;
    GLenum buffers[TARGETS];
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glGenTextures(TARGETS, textures);
    for (int i = 0; i < TARGETS; i++) {
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);
        buffers[i] = GL_COLOR_ATTACHMENT0 + (GLenum)i;
        glFramebufferTexture2D(GL_FRAMEBUFFER, buffers[i], GL_TEXTURE_2D, textures[i], 0);
    }
    glDrawBuffers(TARGETS, buffers);
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glUseProgram(program);
    glViewport(0, 0, 4, 4);
    glBlendColor(constant[0], constant[1], constant[2], constant[3]);
    struct blend b[TARGETS];
    for (int i = 0; i < TARGETS; i++) b[i] = (struct blend){{GL_ONE, GL_ZERO, GL_ONE, GL_ZERO}, {GL_FUNC_ADD, GL_FUNC_ADD}, 0, 15};
    // Only the second buffer blends, with a constant color.
    p_glEnablei(GL_BLEND, 1);
    p_glBlendFunci(1, GL_CONSTANT_COLOR, GL_ONE);
    b[1] = (struct blend){{GL_CONSTANT_COLOR, GL_ONE, GL_CONSTANT_COLOR, GL_ONE}, {GL_FUNC_ADD, GL_FUNC_ADD}, 1, 15};
    drawn_blends(__LINE__, fb, b);
    // Each its own.
    p_glEnablei(GL_BLEND, 0);
    p_glEnablei(GL_BLEND, 3);
    p_glBlendFuncSeparatei(0, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
    p_glBlendEquationSeparatei(0, GL_FUNC_ADD, GL_FUNC_REVERSE_SUBTRACT);
    b[0] = (struct blend){{GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE}, {GL_FUNC_ADD, GL_FUNC_REVERSE_SUBTRACT}, 1, 13};
    p_glBlendEquationi(3, GL_MAX);
    b[3] = (struct blend){{GL_ONE, GL_ZERO, GL_ONE, GL_ZERO}, {GL_MAX, GL_MAX}, 1, 7};
    drawn_blends(__LINE__, fb, b);
    GLint v = 0;
    glGetIntegeri_v(GL_BLEND_SRC_RGB, 1, &v);
    SAME(v, GL_CONSTANT_COLOR);
    glGetIntegeri_v(GL_BLEND_EQUATION_ALPHA, 0, &v);
    SAME(v, GL_FUNC_REVERSE_SUBTRACT);
    glGetIntegeri_v(GL_BLEND_EQUATION_RGB, 3, &v);
    SAME(v, GL_MAX);
    glGetIntegerv(GL_BLEND_DST_RGB, &v);
    SAME(v, GL_ONE_MINUS_SRC_ALPHA);
    GLint mask[4] = {9, 9, 9, 9};
    glGetIntegeri_v(GL_COLOR_WRITEMASK, 0, mask);
    GLint64 wide[4] = {-1, -1, -1, -1};
    glGetInteger64i_v(GL_COLOR_WRITEMASK, 0, wide);
    for (int k = 0; k < 4; k++) EXPECT(wide[k] == mask[k]);
    EXPECT(mask[0] == 1 && mask[1] == 0 && mask[2] == 1 && mask[3] == 1);
    EXPECT(p_glIsEnabledi(GL_BLEND, 0) && !p_glIsEnabledi(GL_BLEND, 2));
    // The shared commands set every buffer's: factors, then equations while the factors agree and the equations do not.
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_COLOR, GL_ONE);
    for (int i = 0; i < TARGETS; i++) { b[i].enabled = 1; b[i].mask = 15; for (int k = 0; k < 4; k++) b[i].factors[k] = k & 1 ? GL_ONE : GL_DST_COLOR; }
    drawn_blends(__LINE__, fb, b);
    glBlendEquation(GL_FUNC_SUBTRACT);
    for (int i = 0; i < TARGETS; i++) b[i].equations[0] = b[i].equations[1] = GL_FUNC_SUBTRACT;
    drawn_blends(__LINE__, fb, b);
    glGetIntegeri_v(GL_BLEND_EQUATION_RGB, 3, &v);
    SAME(v, GL_FUNC_SUBTRACT);
    p_glBlendFunci(8, GL_ONE, GL_ONE);
    ERROR_IS(GL_INVALID_VALUE);
    p_glBlendFunci(0, GL_ONE, GL_FUNC_ADD);
    ERROR_IS(GL_INVALID_ENUM);
    p_glBlendEquationi(0, GL_ONE);
    ERROR_IS(GL_INVALID_ENUM);
    glDisable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ZERO);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(TARGETS, textures);
    glDeleteVertexArrays(1, &array);
    glDeleteProgram(program);
    NO_ERROR();
}

// Four quads of one index list, each at its own base vertex: columns of the surface by their vertices' colors.
static void base_vertices(void) {
    GLuint program = program_of("#version 310 es\nlayout(location = 0) in vec3 at;\nflat out int k;\nvoid main() { k = int(at.z) + gl_InstanceID; gl_Position = vec4(at.xy, 0.0, 1.0); }\n",
        "#version 310 es\nprecision highp float;\nflat in int k;\nout vec4 color;\nvoid main() { color = vec4(float(k) / 255.0, 0.0, 0.0, 1.0); }\n");
    float at[4][4][3];
    for (int q = 0; q < 4; q++) for (int v = 0; v < 4; v++) {
        at[q][v][0] = (float)(q + (v & 1)) / 2 - 1;
        at[q][v][1] = v & 2 ? 1 : -1;
        at[q][v][2] = (float)(10 * (q + 1));
    }
    const uint16_t order[6] = {0, 1, 2, 2, 1, 3}, high[6] = {8, 9, 10, 10, 9, 11};
    GLuint array, own[2];
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenBuffers(2, own);
    glBindBuffer(GL_ARRAY_BUFFER, own[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof at, at, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, own[1]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, 24, NULL, GL_STATIC_DRAW);
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, 12, order);
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 12, 12, high);
    glUseProgram(program);
    glViewport(0, 0, SIDE, SIDE);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL);
    p_glDrawElementsBaseVertex(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL, 4);
    p_glDrawRangeElementsBaseVertex(GL_TRIANGLES, 0, 11, 6, GL_UNSIGNED_SHORT, (const void *)12, 0);
    p_glDrawElementsInstancedBaseVertex(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, (const void *)12, 3, 4);
    NO_ERROR();
    uint8_t got[SIDE][SIDE][4];
    glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (int y = 0; y < SIDE; y++) for (int x = 0; x < SIDE; x++) SAME(got[y][x][0], 10 * (x / (SIDE / 4) + 1) + (x / (SIDE / 4) == 3 ? 2 : 0));
    glDeleteBuffers(2, own);
    glDeleteVertexArrays(1, &array);
    glDeleteProgram(program);
    NO_ERROR();
}

static void extensions(void) {
    static const char *named[] = {"GL_KHR_debug", "GL_KHR_robustness", "GL_EXT_copy_image", "GL_OES_copy_image", "GL_EXT_draw_buffers_indexed", "GL_OES_draw_buffers_indexed",
        "GL_EXT_draw_elements_base_vertex", "GL_OES_draw_elements_base_vertex", "GL_EXT_texture_border_clamp", "GL_OES_texture_border_clamp",
        "GL_OES_texture_stencil8"};
    const char *all = (const char *)glGetString(GL_EXTENSIONS);
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    EXPECT(all != NULL && count > 6);
    // The string is the indexed names, a space between them.
    char joined[4096] = "";
    for (GLint k = 0; k < count; k++) {
        if (k) strcat(joined, " ");
        strcat(joined, (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)k));
    }
    EXPECT(strcmp(all, joined) == 0);
    for (size_t k = 0; k < sizeof named / sizeof *named; k++) EXPECT(strstr(all, named[k]) != NULL);
    glGetStringi(GL_EXTENSIONS, (GLuint)count);
    ERROR_IS(GL_INVALID_VALUE);
}

// GL_KHR_robustness: reads refused whole where the client's buffer is a byte short, and the state of a context without resets.
static void robustness(void) {
    PFNGLGETGRAPHICSRESETSTATUSKHRPROC status = (PFNGLGETGRAPHICSRESETSTATUSKHRPROC)eglGetProcAddress("glGetGraphicsResetStatusKHR");
    PFNGLREADNPIXELSKHRPROC read = (PFNGLREADNPIXELSKHRPROC)eglGetProcAddress("glReadnPixelsKHR");
    PFNGLGETNUNIFORMFVKHRPROC floats = (PFNGLGETNUNIFORMFVKHRPROC)eglGetProcAddress("glGetnUniformfvKHR");
    PFNGLGETNUNIFORMIVKHRPROC ints = (PFNGLGETNUNIFORMIVKHRPROC)eglGetProcAddress("glGetnUniformivKHR");
    PFNGLGETNUNIFORMUIVKHRPROC words = (PFNGLGETNUNIFORMUIVKHRPROC)eglGetProcAddress("glGetnUniformuivKHR");
    EXPECT(status && read && floats && ints && words);
    SAME(status(), GL_NO_ERROR);
    GLint value = -1;
    glGetIntegerv(GL_RESET_NOTIFICATION_STRATEGY_KHR, &value);
    SAME(value, GL_NO_RESET_NOTIFICATION_KHR);
    glGetIntegerv(GL_CONTEXT_ROBUST_ACCESS_KHR, &value);
    SAME(value, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1);
    glClearColor(1, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    uint32_t got[5] = {7, 7, 7, 7, 7};
    read(0, 0, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, 15, got);
    ERROR_IS(GL_INVALID_OPERATION);
    for (int k = 0; k < 5; k++) SAME(got[k], 7);
    read(0, 0, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, 16, got);
    NO_ERROR();
    for (int k = 0; k < 4; k++) SAME(got[k], 0xffff00ff);
    SAME(got[4], 7);
    GLuint program = program_of("#version 310 es\nvoid main() { gl_Position = vec4(0); }",
        "#version 310 es\nprecision highp float; uniform vec3 v; uniform ivec2 i; uniform uvec4 u; out vec4 color;\n"
        "void main() { color = vec4(v, 1) + vec4(i, 0, 0) + vec4(u); }");
    glUseProgram(program);
    glUniform3f(glGetUniformLocation(program, "v"), 1, 2, 3);
    glUniform2i(glGetUniformLocation(program, "i"), -4, 5);
    glUniform4ui(glGetUniformLocation(program, "u"), 6, 7, 8, 4000000000u);
    float f[3] = {0};
    GLint i[2] = {0};
    GLuint u[4] = {0};
    floats(program, glGetUniformLocation(program, "v"), 11, f);
    ERROR_IS(GL_INVALID_OPERATION);
    ints(program, glGetUniformLocation(program, "i"), 7, i);
    ERROR_IS(GL_INVALID_OPERATION);
    words(program, glGetUniformLocation(program, "u"), 15, u);
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(f[0] == 0 && i[0] == 0 && u[0] == 0);
    floats(program, glGetUniformLocation(program, "v"), 12, f);
    ints(program, glGetUniformLocation(program, "i"), 8, i);
    words(program, glGetUniformLocation(program, "u"), 16, u);
    NO_ERROR();
    EXPECT(f[0] == 1 && f[2] == 3 && i[0] == -4 && i[1] == 5 && u[0] == 6 && u[3] == 4000000000u);
    glUseProgram(0);
    glDeleteProgram(program);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, SIDE, EGL_HEIGHT, SIDE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE});
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
#define FIND(type, name) EXPECT(eglGetProcAddress(#name "OES") != NULL); p_##name = (type)eglGetProcAddress(#name "EXT"); EXPECT(p_##name != NULL);
    COMMANDS(FIND)
    extensions();
    copies();
    blending();
    base_vertices();
    robustness();
    // An ES 3.0 context has none of them.
    EGLContext older = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE});
    EXPECT(older != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, older));
    EXPECT(strstr((const char *)glGetString(GL_EXTENSIONS), "GL_EXT_copy_image") == NULL);
    p_glBlendFunci(0, GL_ONE, GL_ONE);
    ERROR_IS(GL_INVALID_OPERATION);
    p_glCopyImageSubData(1, GL_TEXTURE_2D, 0, 0, 0, 0, 1, GL_TEXTURE_2D, 0, 0, 0, 0, 1, 1, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_es32_state: ok");
    return 0;
}
