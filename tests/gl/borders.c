// Border colors the targets' samplers lack (GL_EXT_texture_border_clamp in ES 3.1 contexts), each pixel
// against the filtering computed here:
// - float, normalized, signed normalized, luminance and alpha, swizzled, sRGB and integer textures, nearest and linear, by
//   their own state and by a sampler object's; 3D and array textures; several mips;
// - shadow lookups under each comparison, projective ones and gathers; lookups in the vertex and compute stages, with
//   offsets, levels and gradients; a program of two samplers of which one has such a border;
// - more colors than a context keeps, the state's queries, and the commands and values an ES 3.0 context refuses.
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
#define SIDE 48      // the target's pixels a side: 12 a texel over coordinates -1 to 2 of a 4x4 texture, so weights are 24ths
#define TEXELS 4

static PFNGLTEXPARAMETERIIVEXTPROC p_glTexParameterIiv;
static PFNGLTEXPARAMETERIUIVEXTPROC p_glTexParameterIuiv;
static PFNGLGETTEXPARAMETERIIVEXTPROC p_glGetTexParameterIiv;
static PFNGLGETTEXPARAMETERIUIVEXTPROC p_glGetTexParameterIuiv;
static PFNGLSAMPLERPARAMETERIIVEXTPROC p_glSamplerParameterIiv;
static PFNGLSAMPLERPARAMETERIUIVEXTPROC p_glSamplerParameterIuiv;
static PFNGLGETSAMPLERPARAMETERIIVEXTPROC p_glGetSamplerParameterIiv;
static PFNGLGETSAMPLERPARAMETERIUIVEXTPROC p_glGetSamplerParameterIuiv;

static GLuint program_of(const char *vertex, const char *fragment) {
    GLuint program = glCreateProgram();
    const char *texts[2] = {vertex, fragment};
    for (int k = 0; k < 2; k++) {
        if (texts[k] == NULL) continue;
        GLuint shader = glCreateShader(fragment == NULL ? GL_COMPUTE_SHADER : k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        char log[1024] = "";
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        if (log[0]) fprintf(stderr, "%s\n", log);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}

// The whole target, uv from -1 to 2 across it.
static const char *cover = "#version 310 es\nout vec2 uv;\nvoid main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0; gl_Position = vec4(p - 1.0, 0, 1); uv = p * 1.5 - 1.0; }\n";

static GLuint target_of(GLenum format) {
    static GLuint framebuffer, texture;
    if (!framebuffer) glGenFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    glGenTextures(1, &texture);
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, format, SIDE, SIDE);
    glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, SIDE, SIDE);
    return framebuffer;
}

// Draws with `program` into a 32-bit integer target whose shaders write floatBitsToInt, and compares each pixel with
// `wanted` within `tolerance` (0: the same words).
static float drawn[SIDE][SIDE][4];
static void draw(GLuint program) {
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(0, 0, SIDE, SIDE, GL_RGBA_INTEGER, GL_INT, drawn);
    NO_ERROR();
}

static void same(const char *what, int x, int y, const float *wanted, float tolerance) {
    for (int k = 0; k < 4; k++) {
        float got = drawn[y][x][k];
        if (tolerance == 0 ? memcmp(&got, &wanted[k], 4) != 0 : !(fabsf(got - wanted[k]) <= tolerance)) {
            uint32_t bits;
            memcpy(&bits, &got, 4);
            fprintf(stderr, "%s: pixel (%d, %d) component %d is %g (%08x), expected %g\n", what, x, y, k, got, bits, wanted[k]);
            exit(1);
        }
    }
}

// The texel at (x, y) as the sampler reads it, the border's outside.
static const float *texel_at(float texels[TEXELS][TEXELS][4], const float *border, int x, int y) {
    return x < 0 || y < 0 || x >= TEXELS || y >= TEXELS ? border : texels[y][x];
}

static void filtered(float texels[TEXELS][TEXELS][4], const float *border, int linear, float u, float v, float *out) {
    float s = u * TEXELS, t = v * TEXELS;
    if (!linear) { memcpy(out, texel_at(texels, border, (int)floorf(s), (int)floorf(t)), 16); return; }
    int x = (int)floorf(s - 0.5f), y = (int)floorf(t - 0.5f);
    float a = s - 0.5f - (float)x, b = t - 0.5f - (float)y;
    for (int k = 0; k < 4; k++)
        out[k] = (1 - a) * (1 - b) * texel_at(texels, border, x, y)[k] + a * (1 - b) * texel_at(texels, border, x + 1, y)[k] +
            (1 - a) * b * texel_at(texels, border, x, y + 1)[k] + a * b * texel_at(texels, border, x + 1, y + 1)[k];
}

static float at_pixel(int p) { return ((float)p + 0.5f) / SIDE * 3 - 1; }

// A sampler's components from a format's own, by GL's base formats, then the swizzle.
enum { BASE_R, BASE_RG, BASE_RGB, BASE_RGBA, BASE_L, BASE_A, BASE_LA };
static void expand(int base, const float *c, float one, const char *swizzle, float *out) {
    float v[4] = {c[0], base == BASE_R ? 0 : c[1], base < BASE_RGB ? 0 : c[2], base < BASE_RGBA ? one : c[3]};
    if (base == BASE_L || base == BASE_LA) { v[1] = v[2] = c[0]; if (base == BASE_L) v[3] = one; }
    if (base == BASE_A) v[0] = v[1] = v[2] = 0;
    for (int k = 0; k < 4; k++) out[k] = swizzle[k] == '0' ? 0 : swizzle[k] == '1' ? one : v[swizzle[k] == 'r' ? 0 : swizzle[k] == 'g' ? 1 : swizzle[k] == 'b' ? 2 : 3];
}

static float linear_of(float s) { return s <= 0.04045f ? s / 12.92f : powf((s + 0.055f) / 1.055f, 2.4f); }

static void swizzle_to(GLenum target, const char *swizzle) {
    for (int k = 0; k < 4; k++)
        glTexParameteri(target, GL_TEXTURE_SWIZZLE_R + (GLenum)k, swizzle[k] == '0' ? GL_ZERO : swizzle[k] == '1' ? GL_ONE : swizzle[k] == 'r' ? GL_RED : swizzle[k] == 'g' ? GL_GREEN : swizzle[k] == 'b' ? GL_BLUE : GL_ALPHA);
}

static const float colors[][4] = {{0.25f, 0.5f, 0.75f, 0.375f}, {0, 0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1, 1}, {-0.5f, 2.0f, 0.125f, 1}, {1, 0, 0, 1}, {0, 0, 0, 0.5f}};

static void formats(void) {
    static const struct { const char *name; GLenum internal, client, type; int base; float lo, hi, tolerance; const char *swizzle; int linear, srgb; } cases[] = {
        {"RGBA8", GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, BASE_RGBA, 0, 1, 0.006f, "rgba", 1, 0}, {"RGBA8 swizzled", GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, BASE_RGBA, 0, 1, 0.006f, "a0b1", 1, 0},
        {"RGB8", GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE, BASE_RGB, 0, 1, 0.006f, "rgba", 1, 0}, {"RGB8 swizzled", GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE, BASE_RGB, 0, 1, 0.006f, "bgra", 1, 0},
        {"R8", GL_R8, GL_RED, GL_UNSIGNED_BYTE, BASE_R, 0, 1, 0.006f, "rgba", 1, 0}, {"RG8", GL_RG8, GL_RG, GL_UNSIGNED_BYTE, BASE_RG, 0, 1, 0.006f, "rrrg", 1, 0},
        {"LUMINANCE", GL_LUMINANCE, GL_LUMINANCE, GL_UNSIGNED_BYTE, BASE_L, 0, 1, 0.006f, "rgba", 1, 0}, {"ALPHA", GL_ALPHA, GL_ALPHA, GL_UNSIGNED_BYTE, BASE_A, 0, 1, 0.006f, "rgba", 1, 0},
        {"LUMINANCE_ALPHA", GL_LUMINANCE_ALPHA, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, BASE_LA, 0, 1, 0.006f, "rgba", 1, 0},
        {"SRGB8_ALPHA8", GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, BASE_RGBA, 0, 1, 0.012f, "rgba", 1, 1}, {"RGBA8_SNORM", GL_RGBA8_SNORM, GL_RGBA, GL_BYTE, BASE_RGBA, -1, 1, 0.012f, "rgba", 1, 0},
        {"RGBA16F", GL_RGBA16F, GL_RGBA, GL_FLOAT, BASE_RGBA, -1e9f, 1e9f, 0.012f, "rgba", 1, 0}, {"R11F_G11F_B10F", GL_R11F_G11F_B10F, GL_RGB, GL_FLOAT, BASE_RGB, 0, 1e9f, 0.03f, "rgba", 1, 0},
        {"RGBA32F", GL_RGBA32F, GL_RGBA, GL_FLOAT, BASE_RGBA, -1e9f, 1e9f, 1e-6f, "rgba", 0, 0}, {"DEPTH_COMPONENT32F", GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, BASE_R, -1e9f, 1e9f, 1e-6f, "rgba", 0, 0},
    };
    GLuint program = program_of(cover, "#version 310 es\nprecision highp float; uniform highp sampler2D t; in vec2 uv; out ivec4 c;\nvoid main() { c = floatBitsToInt(textureLod(t, uv, 0.0)); }\n");
    target_of(GL_RGBA32I);
    GLuint sampler;
    glGenSamplers(1, &sampler);
    for (size_t f = 0; f < sizeof cases / sizeof *cases; f++) {
        int count = cases[f].base == BASE_R || cases[f].base == BASE_L || cases[f].base == BASE_A ? 1 : cases[f].base == BASE_RG || cases[f].base == BASE_LA ? 2 : cases[f].base == BASE_RGB ? 3 : 4;
        uint8_t bytes[TEXELS * TEXELS * 4];
        float floats[TEXELS * TEXELS * 4], texels[TEXELS][TEXELS][4];
        for (int y = 0, k = 0; y < TEXELS; y++) for (int x = 0; x < TEXELS; x++) {
            float own[4] = {0, 0, 0, 0};
            for (int n = 0; n < count; n++, k++) {
                bytes[k] = (uint8_t)((unsigned)(k * 73 + 29) & 0xff);
                // (Depths are uploaded clamped to [0, 1].)
                floats[k] = (float)bytes[k] / (cases[f].client == GL_DEPTH_COMPONENT ? 256 : 128);
                float v = cases[f].type == GL_FLOAT ? floats[k] : cases[f].type == GL_BYTE ? fmaxf((float)(int8_t)bytes[k] / 127, -1) : (float)bytes[k] / 255;
                if (cases[f].srgb && n < 3) v = linear_of(v);
                own[cases[f].base == BASE_A ? 3 : cases[f].base == BASE_LA && n == 1 ? 3 : n] = v;
            }
            expand(cases[f].base, own, 1, cases[f].swizzle, texels[y][x]);
        }
        GLuint texture;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)cases[f].internal, TEXELS, TEXELS, 0, cases[f].client, cases[f].type, cases[f].type == GL_FLOAT ? (void *)floats : (void *)bytes);
        swizzle_to(GL_TEXTURE_2D, cases[f].swizzle);
        for (int by_sampler = 0; by_sampler < 2; by_sampler++) for (int linear = 0; linear <= cases[f].linear; linear++) for (size_t b = 0; b < sizeof colors / sizeof *colors; b++) {
            GLint filter = linear ? GL_LINEAR : GL_NEAREST;
            GLenum names[4] = {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER, GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T};
            GLint values[4] = {filter, filter, GL_CLAMP_TO_BORDER_EXT, GL_CLAMP_TO_BORDER_EXT};
            for (int k = 0; k < 4; k++) if (by_sampler) glSamplerParameteri(sampler, names[k], values[k]); else glTexParameteri(GL_TEXTURE_2D, names[k], values[k]);
            if (by_sampler) glSamplerParameterfv(sampler, GL_TEXTURE_BORDER_COLOR_EXT, colors[b]); else glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, colors[b]);
            glBindSampler(0, by_sampler ? sampler : 0);
            float clamped[4], border[4];
            for (int k = 0; k < 4; k++) clamped[k] = fminf(fmaxf(colors[b][k], cases[f].lo), cases[f].hi);
            expand(cases[f].base, clamped, 1, cases[f].swizzle, border);
            draw(program);
            for (int y = 0; y < SIDE; y++) for (int x = 0; x < SIDE; x++) {
                float wanted[4];
                filtered(texels, border, linear, at_pixel(x), at_pixel(y), wanted);
                same(cases[f].name, x, y, wanted, cases[f].tolerance);
            }
        }
        glBindSampler(0, 0);
        glDeleteTextures(1, &texture);
    }
    glDeleteSamplers(1, &sampler);
    glDeleteProgram(program);
}

static void integers(void) {
    GLuint programs[2] = {program_of(cover, "#version 310 es\nprecision highp float; uniform highp isampler2D t; in vec2 uv; out ivec4 c;\nvoid main() { c = texture(t, uv); }\n"),
        program_of(cover, "#version 310 es\nprecision highp float; uniform highp usampler2D t; in vec2 uv; out ivec4 c;\nvoid main() { c = ivec4(texture(t, uv)); }\n")};
    target_of(GL_RGBA32I);
    static const GLint borders[][4] = {{-7, 100, 3, 9}, {0, 0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1, 1}, {2000000000, 1, 1, 1}};
    for (int unsigned_ = 0; unsigned_ < 2; unsigned_++) for (int narrow = 0; narrow < 2; narrow++) for (size_t b = 0; b < sizeof borders / sizeof *borders; b++) {
        GLint texels[TEXELS][TEXELS][4];
        for (int k = 0; k < TEXELS * TEXELS * 4; k++) (&texels[0][0][0])[k] = k % 3;
        GLuint texture;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        GLenum internal = unsigned_ ? (narrow ? GL_R32UI : GL_RGBA32UI) : (narrow ? GL_R32I : GL_RGBA32I);
        GLint one[TEXELS][TEXELS];
        for (int y = 0; y < TEXELS; y++) for (int x = 0; x < TEXELS; x++) one[y][x] = texels[y][x][0];
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internal, TEXELS, TEXELS, 0, narrow ? GL_RED_INTEGER : GL_RGBA_INTEGER, unsigned_ ? GL_UNSIGNED_INT : GL_INT, narrow ? (void *)one : (void *)texels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_EXT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER_EXT);
        if (unsigned_) p_glTexParameterIuiv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, (const GLuint *)borders[b]);
        else p_glTexParameterIiv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, borders[b]);
        GLint back[4];
        if (unsigned_) p_glGetTexParameterIuiv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, (GLuint *)back); else p_glGetTexParameterIiv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, back);
        EXPECT(memcmp(back, borders[b], 16) == 0);
        draw(programs[unsigned_]);
        for (int y = 0; y < SIDE; y++) for (int x = 0; x < SIDE; x++) {
            int s = x * 12 / SIDE - TEXELS, t = y * 12 / SIDE - TEXELS;
            int in = s >= 0 && t >= 0 && s < TEXELS && t < TEXELS;
            GLint wanted[4];
            for (int k = 0; k < 4; k++) wanted[k] = narrow && k ? k == 3 : in ? texels[t][s][k] : borders[b][k];
            float words[4];
            memcpy(words, wanted, 16);
            same(unsigned_ ? "unsigned" : "signed", x, y, words, 0);
        }
        glDeleteTextures(1, &texture);
    }
    glDeleteProgram(programs[0]);
    glDeleteProgram(programs[1]);
}

static int compared(GLenum func, float reference, float depth) {
    switch (func) {
        case GL_LESS: return reference < depth;
        case GL_LEQUAL: return reference <= depth;
        case GL_GREATER: return reference > depth;
        case GL_GEQUAL: return reference >= depth;
        case GL_EQUAL: return reference == depth;
        case GL_NOTEQUAL: return reference != depth;
        default: return func == GL_ALWAYS;
    }
}

// Shadow lookups: linear ones of comparisons, projective, and gathered.
static void shadows(void) {
    GLuint programs[3] = {
        program_of(cover, "#version 310 es\nprecision highp float; uniform highp sampler2DShadow t; uniform float r; in vec2 uv; out ivec4 c;\nvoid main() { c = floatBitsToInt(vec4(texture(t, vec3(uv, r)))); }\n"),
        program_of(cover, "#version 310 es\nprecision highp float; uniform highp sampler2DShadow t; uniform float r; in vec2 uv; out ivec4 c;\nvoid main() { c = floatBitsToInt(vec4(textureProj(t, vec4(uv, r, 1.0) * 2.0))); }\n"),
        program_of(cover, "#version 310 es\nprecision highp float; uniform highp sampler2DShadow t; uniform float r; in vec2 uv; out ivec4 c;\nvoid main() { c = floatBitsToInt(textureGather(t, uv, r)); }\n")};
    target_of(GL_RGBA32I);
    float texels[TEXELS][TEXELS];
    for (int k = 0; k < TEXELS * TEXELS; k++) (&texels[0][0])[k] = (float)((k * 7) % 17) / 16;
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, TEXELS, TEXELS, 0, GL_DEPTH_COMPONENT, GL_FLOAT, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_EXT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER_EXT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    static const float borders[] = {0.5f, 0.375f, 0, 1, 1.5f, -INFINITY}, references[] = {0.375f, 0.625f, 0, 1, 1.25f, -0.5f};
    for (GLenum func = GL_NEVER; func <= GL_ALWAYS; func++) for (int b = 0; b < 6; b++) for (int r = 0; r < 6; r++) for (int p = 0; p < 3; p++) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, (GLint)func);
        float color[4] = {borders[b], 0.1f, 0.2f, 0.3f};
        glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, color);
        glUseProgram(programs[p]);
        glUniform1f(glGetUniformLocation(programs[p], "r"), references[r]);
        draw(programs[p]);
        float results[TEXELS][TEXELS][4], border[4], wanted[4];
        for (int k = 0; k < 4; k++) {
            border[k] = (float)compared(func, references[r], borders[b]);
            for (int n = 0; n < TEXELS * TEXELS; n++) results[n / TEXELS][n % TEXELS][k] = (float)compared(func, references[r], (&texels[0][0])[n]);
        }
        for (int y = 0; y < SIDE; y++) for (int x = 0; x < SIDE; x++) {
            if (p < 2) filtered(results, border, 1, at_pixel(x), at_pixel(y), wanted);
            else {
                int s = (int)floorf(at_pixel(x) * TEXELS - 0.5f), t = (int)floorf(at_pixel(y) * TEXELS - 0.5f);
                static const int xs[4] = {0, 1, 1, 0}, ys[4] = {1, 1, 0, 0};
                for (int k = 0; k < 4; k++) wanted[k] = texel_at(results, border, s + xs[k], t + ys[k])[0];
            }
            same("shadow", x, y, wanted, 0.006f);
        }
    }
    glDeleteTextures(1, &texture);
    for (int p = 0; p < 3; p++) glDeleteProgram(programs[p]);
}

// Lookups of other forms and stages: each gives the border at coordinates past the texture, and a texel's half beside one.
static void forms(void) {
    target_of(GL_RGBA32I);
    static const float color[4] = {0.25f, 0.5f, 0.75f, 0.375f};
    uint8_t white[8 * 8 * 8 * 4];
    memset(white, 255, sizeof white);
    GLuint textures[3];
    static const GLenum targets[3] = {GL_TEXTURE_2D, GL_TEXTURE_3D, GL_TEXTURE_2D_ARRAY};
    glGenTextures(3, textures);
    for (int k = 0; k < 3; k++) {
        glActiveTexture(GL_TEXTURE0 + (GLenum)k);
        glBindTexture(targets[k], textures[k]);
        if (k == 0) glTexStorage2D(targets[k], 4, GL_RGBA8, 8, 8); else glTexStorage3D(targets[k], 4, GL_RGBA8, 8, 8, 8);
        for (int level = 0; level < 4; level++) {
            if (k == 0) glTexSubImage2D(targets[k], level, 0, 0, 8 >> level, 8 >> level, GL_RGBA, GL_UNSIGNED_BYTE, white);
            else glTexSubImage3D(targets[k], level, 0, 0, 0, 8 >> level, 8 >> level, k == 1 ? 8 >> level : 8, GL_RGBA, GL_UNSIGNED_BYTE, white);
        }
        glTexParameteri(targets[k], GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(targets[k], GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(targets[k], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_EXT);
        glTexParameteri(targets[k], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER_EXT);
        glTexParameteri(targets[k], GL_TEXTURE_WRAP_R, GL_CLAMP_TO_BORDER_EXT);
        glTexParameterfv(targets[k], GL_TEXTURE_BORDER_COLOR_EXT, color);
    }
    glActiveTexture(GL_TEXTURE0);
    NO_ERROR();
    // Each expression, and the border's weight in it.
    static const struct { const char *text; float weight; int component; } lookups[] = {
        {"texture(a, vec2(1.0, 0.5))", 0.5f, -1}, {"texture(a, vec2(3.0, 0.5))", 1, -1}, {"texture(a, vec2(0.5, 0.5))", 0, -1}, {"texture(a, vec2(-1.0, 0.5), 1.0)", 1, -1},
        {"textureLod(a, vec2(1.0, 0.5), 1.5)", 0.5f, -1}, {"textureOffset(a, vec2(0.9375, 0.5), ivec2(1, 0))", 1, -1}, {"textureProj(a, vec3(2.0, 1.0, 2.0))", 0.5f, -1},
        {"textureGrad(a, vec2(1.0, 0.5), vec2(0.25, 0.0), vec2(0.0, 0.25))", 0.5f, -1}, {"textureGather(a, vec2(-1.0, 0.5), 2)", 1, 2}, {"textureGather(a, vec2(-1.0, 0.5))", 1, 0},
        {"textureGatherOffset(a, vec2(0.5, 0.5), ivec2(6, 0), 3)", 1, 3},
        {"texture(b, vec3(0.5, 0.5, 1.0))", 0.5f, -1}, {"texture(b, vec3(0.5, 0.5, -1.0))", 1, -1}, {"texture(d, vec3(1.0, 0.5, 9.0))", 0.5f, -1}, {"texture(d, vec3(1.0, 1.0, 2.0))", 0.75f, -1}};
    static const char *head = "precision highp float; precision highp int; uniform highp sampler2D a; uniform highp sampler3D b; uniform highp sampler2DArray d;\n";
    for (int stage = 0; stage < 3; stage++) for (size_t k = 0; k < sizeof lookups / sizeof *lookups; k++) {
        // A bias is the fragment stage's alone.
        if (stage && strstr(lookups[k].text, ", 1.0)") && !strstr(lookups[k].text, "vec3")) continue;
        char first[2048], second[2048];
        GLuint program, buffer = 0;
        if (stage == 0) {
            snprintf(second, sizeof second, "#version 310 es\n%sout ivec4 c;\nvoid main() { c = floatBitsToInt(%s); }\n", head, lookups[k].text);
            program = program_of(cover, second);
        } else if (stage == 1) {
            snprintf(first, sizeof first, "#version 310 es\n%sflat out ivec4 v;\nvoid main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0; gl_Position = vec4(p - 1.0, 0, 1); v = floatBitsToInt(%s); }\n", head, lookups[k].text);
            program = program_of(first, "#version 310 es\nprecision highp int; flat in ivec4 v; out ivec4 c;\nvoid main() { c = v; }\n");
        } else {
            snprintf(first, sizeof first, "#version 310 es\nlayout(local_size_x = 1) in;\n%slayout(std430, binding = 0) buffer B { ivec4 c; };\nvoid main() { c = floatBitsToInt(%s); }\n", head, lookups[k].text);
            program = program_of(first, NULL);
        }
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "b"), 1);
        glUniform1i(glGetUniformLocation(program, "d"), 2);
        if (stage < 2) draw(program);
        else {
            glGenBuffers(1, &buffer);
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
            glBufferData(GL_SHADER_STORAGE_BUFFER, 16, NULL, GL_STATIC_READ);
            glDispatchCompute(1, 1, 1);
            glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
            void *mapped = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 16, GL_MAP_READ_BIT);
            EXPECT(mapped != NULL);
            for (int n = 0; n < SIDE * SIDE; n++) memcpy(drawn[n / SIDE][n % SIDE], mapped, 16);
            glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
            glDeleteBuffers(1, &buffer);
        }
        NO_ERROR();
        float wanted[4];
        for (int n = 0; n < 4; n++) wanted[n] = 1 - lookups[k].weight + lookups[k].weight * color[lookups[k].component < 0 ? n : lookups[k].component];
        same(lookups[k].text, SIDE / 2, SIDE / 2, wanted, 0.006f);
        glDeleteProgram(program);
    }
    glDeleteTextures(3, textures);
}

// A program of two samplers whose borders change from native colors to others and back between draws of one pass, other
// programs' draws of the same textures among them; then more colors than a context keeps ids for.
static void mixes(void) {
    GLuint both = program_of(cover, "#version 310 es\nprecision highp float; uniform highp sampler2D a, b; in vec2 uv; out ivec4 c;\nvoid main() { c = floatBitsToInt(vec4(textureLod(a, vec2(2.0), 0.0).rg, textureLod(b, vec2(2.0), 0.0).rg)); }\n");
    GLuint one = program_of(cover, "#version 310 es\nprecision highp float; uniform highp sampler2D a; in vec2 uv; out ivec4 c;\nvoid main() { c = floatBitsToInt(textureLod(a, vec2(2.0), 0.0)); }\n");
    glUseProgram(both);
    glUniform1i(glGetUniformLocation(both, "b"), 1);
    target_of(GL_RGBA32I);
    GLuint textures[2];
    glGenTextures(2, textures);
    for (int k = 1; k >= 0; k--) {
        glActiveTexture(GL_TEXTURE0 + (GLenum)k);
        glBindTexture(GL_TEXTURE_2D, textures[k]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_EXT);
    }
    glEnable(GL_SCISSOR_TEST);
    float expected[SIDE][4];
    for (int x = 0; x < SIDE; x++) {
        float a[4] = {1, 1, 1, 1}, b[4] = {0, 0, 0, 0};
        if (x % 3) { a[0] = (float)x / 64; b[1] = (float)(x % 5) / 8; }
        glActiveTexture(GL_TEXTURE1);
        glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, b);
        glActiveTexture(GL_TEXTURE0);
        glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, a);
        glScissor(x, 0, 1, SIDE);
        glUseProgram(x % 2 ? both : one);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        const float two[4] = {a[0], a[1], b[0], b[1]};
        memcpy(expected[x], x % 2 ? two : a, 16);
    }
    glDisable(GL_SCISSOR_TEST);
    glReadPixels(0, 0, SIDE, SIDE, GL_RGBA_INTEGER, GL_INT, drawn);
    NO_ERROR();
    for (int x = 0; x < SIDE; x++) same("mixed borders", x, 5, expected[x], 1e-6f);
    // 9,000 colors, of which a context keeps 4,096: every draw its own, in 1x1 scissors, read back each full target.
    glEnable(GL_SCISSOR_TEST);
    glUseProgram(one);
    for (int n = 0; n < 9000; n++) {
        int k = n % (SIDE * SIDE);
        float color[4] = {(float)n / 9000, 0.5f, 0.25f, 0.125f};
        glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, color);
        glScissor(k % SIDE, k / SIDE, 1, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        if (k == SIDE * SIDE - 1 || n == 8999) {
            glReadPixels(0, 0, SIDE, SIDE, GL_RGBA_INTEGER, GL_INT, drawn);
            for (int j = 0; j <= k; j++) {
                float wanted[4] = {(float)(n - k + j) / 9000, 0.5f, 0.25f, 0.125f};
                same("many colors", j % SIDE, j / SIDE, wanted, 1e-6f);
            }
        }
    }
    glDisable(GL_SCISSOR_TEST);
    NO_ERROR();
    glDeleteTextures(2, textures);
    glDeleteProgram(both);
    glDeleteProgram(one);
}

static void state(void) {
    GLuint texture, sampler;
    glGenTextures(1, &texture);
    glGenSamplers(1, &sampler);
    glBindTexture(GL_TEXTURE_2D, texture);
    GLfloat f[4] = {9, 9, 9, 9};
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, f);
    EXPECT(f[0] == 0 && f[1] == 0 && f[2] == 0 && f[3] == 0);
    const GLint normalized[4] = {2147483647, 0, -2147483647, 1073741824};
    glSamplerParameteriv(sampler, GL_TEXTURE_BORDER_COLOR_EXT, normalized);
    glGetSamplerParameterfv(sampler, GL_TEXTURE_BORDER_COLOR_EXT, f);
    EXPECT(f[0] == 1 && f[1] == 0 && f[2] == -1 && fabsf(f[3] - 0.5f) < 1e-6f);
    const GLint small[4] = {0, 1, 2, -4};
    GLint back[4];
    glSamplerParameteriv(sampler, GL_TEXTURE_BORDER_COLOR_EXT, small);
    glGetSamplerParameteriv(sampler, GL_TEXTURE_BORDER_COLOR_EXT, back);
    EXPECT(memcmp(back, small, sizeof back) == 0);
    const GLint words[4] = {1, -2, 3, -4};
    GLint i[4];
    p_glSamplerParameterIiv(sampler, GL_TEXTURE_BORDER_COLOR_EXT, words);
    p_glGetSamplerParameterIiv(sampler, GL_TEXTURE_BORDER_COLOR_EXT, i);
    EXPECT(memcmp(i, words, sizeof i) == 0);
    const GLuint unsigneds[4] = {1, 4000000000u, 3, 4};
    GLuint u[4];
    p_glSamplerParameterIuiv(sampler, GL_TEXTURE_BORDER_COLOR_EXT, unsigneds);
    p_glGetSamplerParameterIuiv(sampler, GL_TEXTURE_BORDER_COLOR_EXT, u);
    EXPECT(memcmp(u, unsigneds, sizeof u) == 0);
    const GLint wrap = GL_CLAMP_TO_BORDER_EXT;
    p_glSamplerParameterIiv(sampler, GL_TEXTURE_WRAP_R, &wrap);
    glGetSamplerParameteriv(sampler, GL_TEXTURE_WRAP_R, i);
    EXPECT(i[0] == GL_CLAMP_TO_BORDER_EXT);
    NO_ERROR();
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, 1);
    ERROR_IS(GL_INVALID_ENUM);
    glDeleteSamplers(1, &sampler);
    glDeleteTextures(1, &texture);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE});
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
#define FIND(name) EXPECT(eglGetProcAddress(#name "OES") != NULL); *(void **)&p_##name = (void *)eglGetProcAddress(#name "EXT"); EXPECT(p_##name != NULL);
    FIND(glTexParameterIiv) FIND(glTexParameterIuiv) FIND(glGetTexParameterIiv) FIND(glGetTexParameterIuiv)
    FIND(glSamplerParameterIiv) FIND(glSamplerParameterIuiv) FIND(glGetSamplerParameterIiv) FIND(glGetSamplerParameterIuiv)
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    state();
    formats();
    integers();
    shadows();
    forms();
    mixes();
    // ES 3.0 has no borders.
    EGLContext older = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE});
    EXPECT(older != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, older));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_EXT);
    ERROR_IS(GL_INVALID_ENUM);
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR_EXT, colors[0]);
    ERROR_IS(GL_INVALID_ENUM);
    p_glTexParameterIiv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (const GLint[]){GL_REPEAT});
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_borders: ok");
    return 0;
}
