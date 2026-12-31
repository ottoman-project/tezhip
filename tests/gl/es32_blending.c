// Tezhip's advanced blend equations in ES 3.1 contexts (GL_KHR_blend_equation_advanced and _coherent) ES 3.2 ones and
// GL 4.6 core ones, against the specification's functions computed here: each equation over 256 pairs of colors, on
// targets with and without
// alpha, by programs whole and separate; overlapping quads of one draw, a sample each; masks, enables and errors. Host Vulkan's
// contexts are not offered them.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d (%s): expected %s\n", __FILE__, __LINE__, name_of(), #condition); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d (%s): GL error 0x%x, expected %s\n", __FILE__, __LINE__, name_of(), e, #wanted); exit(1); } } while (0)
#define NO_ERROR() ERROR_IS(GL_NO_ERROR)

enum { SIDE = 16, PIXELS = SIDE * SIDE };
static int minor;             // the context's: ES 3.1 or 3.2, or 6 for GL 4.6 core
static int desktop;
static const char *name_of(void) { return desktop ? "GL 4.6" : minor == 1 ? "ES 3.1" : "ES 3.2"; }
static int lists(const char *name) {
    GLint count = 0;
    int seen = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (int k = 0; k < count; k++) seen += !strcmp((const char *)glGetStringi(GL_EXTENSIONS, (GLuint)k), name);
    return seen;
}
static PFNGLBLENDBARRIERKHRPROC barrier;
static PFNGLBLENDEQUATIONIEXTPROC equation_of;
static PFNGLENABLEIEXTPROC enable_of;
static PFNGLDISABLEIEXTPROC disable_of;

static const struct { GLenum equation; const char *name; } equations[] = {{GL_MULTIPLY, "multiply"}, {GL_SCREEN, "screen"}, {GL_OVERLAY, "overlay"},
    {GL_DARKEN, "darken"}, {GL_LIGHTEN, "lighten"}, {GL_COLORDODGE, "colordodge"}, {GL_COLORBURN, "colorburn"}, {GL_HARDLIGHT, "hardlight"},
    {GL_SOFTLIGHT, "softlight"}, {GL_DIFFERENCE, "difference"}, {GL_EXCLUSION, "exclusion"}, {GL_HSL_HUE, "hsl_hue"},
    {GL_HSL_SATURATION, "hsl_saturation"}, {GL_HSL_COLOR, "hsl_color"}, {GL_HSL_LUMINOSITY, "hsl_luminosity"}};
enum { EQUATIONS = sizeof equations / sizeof equations[0] };

// The specification's functions (ES 3.2, tables 15.3 and 15.4), a color at a time.
static double least(const double *c) { return fmin(c[0], fmin(c[1], c[2])); }
static double most(const double *c) { return fmax(c[0], fmax(c[1], c[2])); }
static double luminosity(const double *c) { return 0.30 * c[0] + 0.59 * c[1] + 0.11 * c[2]; }

static void set_luminosity(const double *base, const double *light, double *out) {
    double change = luminosity(light) - luminosity(base), c[3];
    for (int k = 0; k < 3; k++) c[k] = base[k] + change;
    double l = luminosity(c), low = least(c), high = most(c);
    for (int k = 0; k < 3; k++) {
        if (low < 0) c[k] = l + (c[k] - l) * l / (l - low);
        if (high > 1) c[k] = l + (c[k] - l) * (1 - l) / (high - l);
        out[k] = c[k];
    }
}

static void set_both(const double *base, const double *saturation, const double *light, double *out) {
    double low = least(base), spread = most(base) - low, wanted = most(saturation) - least(saturation), c[3];
    for (int k = 0; k < 3; k++) c[k] = spread > 0 ? (base[k] - low) * wanted / spread : 0;
    set_luminosity(c, light, out);
}

static double separate(GLenum e, double s, double d) {
    switch (e) {
        case GL_MULTIPLY: return s * d;
        case GL_SCREEN: return s + d - s * d;
        case GL_OVERLAY: return d <= 0.5 ? 2 * s * d : 1 - 2 * (1 - s) * (1 - d);
        case GL_DARKEN: return fmin(s, d);
        case GL_LIGHTEN: return fmax(s, d);
        case GL_COLORDODGE: return d <= 0 ? 0 : s >= 1 ? 1 : fmin(1, d / (1 - s));
        case GL_COLORBURN: return d >= 1 ? 1 : s <= 0 ? 0 : 1 - fmin(1, (1 - d) / s);
        case GL_HARDLIGHT: return s <= 0.5 ? 2 * s * d : 1 - 2 * (1 - s) * (1 - d);
        case GL_SOFTLIGHT: return s <= 0.5 ? d - (1 - 2 * s) * d * (1 - d) : d <= 0.25 ? d + (2 * s - 1) * d * ((16 * d - 12) * d + 3) : d + (2 * s - 1) * (sqrt(d) - d);
        case GL_DIFFERENCE: return fabs(d - s);
        default: return s + d - 2 * s * d;
    }
}

static void blended(GLenum e, const double *source, double *pixel) {
    double s[3], d[3], f[3], sa = source[3], da = pixel[3];
    for (int k = 0; k < 3; k++) { s[k] = sa > 0 ? source[k] / sa : 0; d[k] = da > 0 ? pixel[k] / da : 0; }
    if (e == GL_HSL_HUE) set_both(s, d, d, f);
    else if (e == GL_HSL_SATURATION) set_both(d, s, d, f);
    else if (e == GL_HSL_COLOR) set_luminosity(s, d, f);
    else if (e == GL_HSL_LUMINOSITY) set_luminosity(d, s, f);
    else for (int k = 0; k < 3; k++) f[k] = separate(e, s[k], d[k]);
    double both = sa * da, alone = sa * (1 - da), left = da * (1 - sa);
    for (int k = 0; k < 3; k++) pixel[k] = f[k] * both + s[k] * alone + d[k] * left;
    pixel[3] = both + alone + left;
}

static GLuint compiled(GLenum stage, const char *body, const char *support, int good_wanted) {
    char text[4096];
    snprintf(text, sizeof text, "#version %s\n%sprecision highp float;\n%s%s%s%s", desktop ? "460 core" : minor == 1 ? "310 es" : "320 es",
        (!desktop && minor == 2) || stage != GL_FRAGMENT_SHADER ? "" : "#extension GL_KHR_blend_equation_advanced : require\n",
        support ? "layout(blend_support_" : "", support ? support : "", support ? ") out;\n" : "", body);
    const char *source = text;
    GLuint shader = glCreateShader(stage);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint good = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
    if (good != good_wanted) { char log[2048]; glGetShaderInfoLog(shader, sizeof log, NULL, log); fprintf(stderr, "compile %d:\n%s\n%s\n", good, log, text); exit(1); }
    return shader;
}

// Quads over the target, an instance each.
static const char *quad = "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0.0, 1.0); }\n";
static const char *texel = "uniform sampler2D colors;\nlayout(location = 0) out vec4 color;\nvoid main() { color = texelFetch(colors, ivec2(gl_FragCoord.xy), 0); }\n";

static GLuint program_of(const char *vertex, const char *fragment, const char *support) {
    GLuint program = glCreateProgram(), a = compiled(GL_VERTEX_SHADER, vertex, NULL, 1), b = compiled(GL_FRAGMENT_SHADER, fragment, support, 1);
    glAttachShader(program, a);
    glAttachShader(program, b);
    glLinkProgram(program);
    GLint good = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &good);
    if (!good) { char log[2048]; glGetProgramInfoLog(program, sizeof log, NULL, log); fprintf(stderr, "link: %s\n", log); }
    EXPECT(good);
    glDeleteShader(a);
    glDeleteShader(b);
    return program;
}

// Premultiplied colors; alphas and components of 0 and 1 among them.
static void colors_of(uint32_t seed, uint8_t *out) {
    for (int p = 0; p < PIXELS; p++) {
        uint32_t v[4];
        for (int k = 0; k < 4; k++) { seed = seed * 1664525u + 1013904223u; uint32_t r = seed >> 16; v[k] = r % 5 == 0 ? 0 : r % 5 == 1 ? 255 : (r >> 4) & 255; }
        for (int k = 0; k < 3; k++) out[4 * p + k] = (uint8_t)((v[k] * v[3] + 127) / 255);
        out[4 * p + 3] = (uint8_t)v[3];
    }
}

static GLuint texture_of(GLenum format, const uint8_t *bytes) {
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, format, SIDE, SIDE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if (bytes) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIDE, SIDE, format == GL_RGB8 ? GL_RGB : GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    return texture;
}

static void compare(const char *what, GLenum e, const uint8_t *source, const uint8_t *before, int opaque, int within) {
    uint8_t got[4 * PIXELS];
    glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, got);
    NO_ERROR();
    for (int p = 0; p < PIXELS; p++) {
        double s[4], d[4];
        for (int k = 0; k < 4; k++) { s[k] = source[4 * p + k] / 255.0; d[k] = before[4 * p + k] / 255.0; }
        if (opaque) d[3] = 1;
        blended(e, s, d);
        if (opaque) d[3] = 1;
        for (int k = 0; k < 4; k++) {
            double wanted = fmin(fmax(d[k], 0), 1) * 255;
            if (fabs(got[4 * p + k] - wanted) > within) {
                fprintf(stderr, "%s, %s, equation 0x%x: pixel %d component %d is %d, expected %.2f (source %d %d %d %d, before %d %d %d %d)\n", name_of(), what, e, p, k,
                    got[4 * p + k], wanted, source[4 * p], source[4 * p + 1], source[4 * p + 2], source[4 * p + 3], before[4 * p], before[4 * p + 1], before[4 * p + 2], before[4 * p + 3]);
                exit(1);
            }
        }
    }
}

static void functions(void) {
    uint8_t source[4 * PIXELS], before[4 * PIXELS], rgb[3 * PIXELS];
    colors_of(11, source);
    colors_of(977, before);
    for (int p = 0; p < PIXELS; p++) memcpy(rgb + 3 * p, before + 4 * p, 3);
    GLuint from = texture_of(GL_RGBA8, source), all = program_of(quad, texel, "all_equations"), fb;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glEnable(GL_BLEND);
    for (int e = 0; e < EQUATIONS; e++) {
        GLuint own = program_of(quad, texel, equations[e].name);
        for (int opaque = 0; opaque < 2; opaque++) {
            GLuint to = texture_of(opaque ? GL_RGB8 : GL_RGBA8, opaque ? rgb : before);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, to, 0);
            glBindTexture(GL_TEXTURE_2D, from);
            glUseProgram(opaque ? all : own);
            glBlendEquation(equations[e].equation);
            GLint now = 0;
            glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &now);
            EXPECT((GLenum)now == equations[e].equation);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            compare(opaque ? "without alpha" : "with alpha", equations[e].equation, source, before, opaque, 2);
            glDeleteTextures(1, &to);
        }
        glDeleteProgram(own);
    }
    // A separate program each stage.
    GLuint parts[2], pipeline;
    char text[2][1024];
    const char *sources[2] = {text[0], text[1]};
    snprintf(text[0], sizeof text[0], "#version %s\n%s", desktop ? "410 core\nout gl_PerVertex { vec4 gl_Position; };" : "310 es", quad);
    snprintf(text[1], sizeof text[1], "#version %s\n#extension GL_KHR_blend_equation_advanced : require\nprecision highp float;\nlayout(blend_support_overlay, blend_support_screen) out;\n%s", desktop ? "410 core" : "310 es", texel);
    for (int k = 0; k < 2; k++) {
        parts[k] = glCreateShaderProgramv(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER, 1, &sources[k]);
        GLint good = 0;
        glGetProgramiv(parts[k], GL_LINK_STATUS, &good);
        EXPECT(good);
    }
    glGenProgramPipelines(1, &pipeline);
    glUseProgramStages(pipeline, GL_VERTEX_SHADER_BIT, parts[0]);
    glUseProgramStages(pipeline, GL_FRAGMENT_SHADER_BIT, parts[1]);
    glUseProgram(0);
    glBindProgramPipeline(pipeline);
    GLuint to = texture_of(GL_RGBA8, before);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, to, 0);
    glBindTexture(GL_TEXTURE_2D, from);
    glBlendEquation(GL_SCREEN);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    compare("separate programs", GL_SCREEN, source, before, 0, 2);
    glBlendEquation(GL_MULTIPLY);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindProgramPipeline(0);
    glDeleteProgramPipelines(1, &pipeline);

    // Buffer 0's own equation and enable (the others' draw buffers are GL_NONE), then an ordinary equation again.
    glUseProgram(all);
    glDisable(GL_BLEND);
    enable_of(GL_BLEND, 0);
    glBlendEquation(GL_FUNC_ADD);
    equation_of(0, GL_DARKEN);
    equation_of(3, GL_LIGHTEN);
    glBindTexture(GL_TEXTURE_2D, to);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, before);
    glBindTexture(GL_TEXTURE_2D, from);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    compare("buffer 0's equation", GL_DARKEN, source, before, 0, 2);
    disable_of(GL_BLEND, 0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    uint8_t got[4 * PIXELS];
    glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, got);
    EXPECT(!memcmp(got, source, sizeof got));
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (int k = 0; k < 4 * PIXELS; k++) EXPECT(got[k] == (source[k] > 127 ? 255 : 2 * source[k]));
    glDisable(GL_BLEND);
    NO_ERROR();
    glDeleteTextures(1, &to);
    glDeleteTextures(1, &from);
    glDeleteProgram(all);
    glDeleteProgram(parts[0]);
    glDeleteProgram(parts[1]);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fb);
}

// Quads of one draw over each other, each blended over those before it; then the default framebuffer, with a color mask.
static void overlapping(void) {
    static const char *stack = "flat out int id;\nvoid main() { id = gl_InstanceID; gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0.0, 1.0); }\n";
    static const char *layer = "flat in int id;\nuniform vec4 colors[6];\nlayout(location = 0) out vec4 color[1];\nvoid main() { color[0] = colors[id]; }\n";
    static const float colors[6][4] = {{0.6f, 0.2f, 0.1f, 0.8f}, {0.1f, 0.5f, 0.3f, 0.6f}, {0.3f, 0.3f, 0.9f, 1}, {0.05f, 0.2f, 0.1f, 0.3f}, {0.7f, 0.1f, 0.4f, 0.7f}, {0.2f, 0.4f, 0.2f, 0.5f}};
    GLuint program = program_of(stack, layer, "all_equations"), fb, to = texture_of(GL_RGBA8, NULL);
    glUseProgram(program);
    glUniform4fv(glGetUniformLocation(program, "colors"), 6, colors[0]);
    glGenFramebuffers(1, &fb);
    glEnable(GL_BLEND);
    for (int surface = 0; surface < 2; surface++) {
        glBindFramebuffer(GL_FRAMEBUFFER, surface ? 0 : fb);
        if (!surface) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, to, 0);
        for (int e = 0; e < EQUATIONS; e++) {
            double wanted[4] = {0.25, 0.5, 0.4, 0.8};
            glClearColor(0.25f, 0.5f, 0.4f, 0.8f);
            glClear(GL_COLOR_BUFFER_BIT);
            if (surface) glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_TRUE);
            glBlendEquation(equations[e].equation);
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 6);
            barrier();
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            for (int n = 0; n < 6; n++) {
                double source[4];
                for (int k = 0; k < 4; k++) source[k] = colors[n][k];
                blended(equations[e].equation, source, wanted);
                for (int k = 0; k < 4; k++) wanted[k] = floor(fmin(fmax(wanted[k], 0), 1) * 255 + 0.5) / 255;
                if (surface) wanted[1] = 128 / 255.0;
            }
            uint8_t got[4 * PIXELS];
            glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, got);
            NO_ERROR();
            for (int p = 0; p < PIXELS; p++) for (int k = 0; k < 4; k++) {
                if (fabs(got[4 * p + k] - wanted[k] * 255) <= 4) continue;
                fprintf(stderr, "%s, six quads, surface %d, equation 0x%x: pixel %d component %d is %d, expected %.1f\n", name_of(), surface, equations[e].equation, p, k, got[4 * p + k], wanted[k] * 255);
                exit(1);
            }
        }
    }
    glDisable(GL_BLEND);
    glDeleteTextures(1, &to);
    glDeleteFramebuffers(1, &fb);
    glDeleteProgram(program);
}

// Four samples a pixel: a triangle's edge crosses pixels, whose samples then blend by GL_DIFFERENCE each with its own color.
// |0 - 0.5| and |1 - 0.5| are both 0.5, so every pixel is; blended by their average, an edge pixel would be darker.
static void samples(void) {
    static const char *corner = "void main() { gl_Position = vec4(gl_VertexID == 1 ? 1.0 : -1.0, gl_VertexID == 2 ? 0.9 : -1.0, 0.0, 1.0); }\n";
    static const char *gray = "uniform vec4 tint;\nlayout(location = 0) out vec4 color;\nvoid main() { color = tint; }\n";
    GLuint edge = program_of(corner, gray, NULL), whole = program_of(quad, gray, "difference"), fb[2], rb[2];
    glGenFramebuffers(2, fb);
    glGenRenderbuffers(2, rb);
    for (int k = 0; k < 2; k++) {
        glBindRenderbuffer(GL_RENDERBUFFER, rb[k]);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, k ? 0 : 4, GL_RGBA8, SIDE, SIDE);
        glBindFramebuffer(GL_FRAMEBUFFER, fb[k]);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb[k]);
    }
    int edges = 0;
    for (int blend = 0; blend < 2; blend++) {
        glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(edge);
        glUniform4f(glGetUniformLocation(edge, "tint"), 1, 1, 1, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        if (blend) {
            glUseProgram(whole);
            glUniform4f(glGetUniformLocation(whole, "tint"), 0.5f, 0.5f, 0.5f, 1);
            glEnable(GL_BLEND);
            glBlendEquation(GL_DIFFERENCE);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glDisable(GL_BLEND);
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fb[0]);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb[1]);
        glBlitFramebuffer(0, 0, SIDE, SIDE, 0, 0, SIDE, SIDE, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
        uint8_t got[4 * PIXELS];
        glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, got);
        NO_ERROR();
        for (int p = 0; p < PIXELS; p++) {
            if (!blend) { edges += got[4 * p] > 0 && got[4 * p] < 255; continue; }
            if (abs(got[4 * p] - 128) > 2) { fprintf(stderr, "%s: a pixel of samples blended to %d, expected 128\n", name_of(), got[4 * p]); exit(1); }
        }
    }
    EXPECT(edges > 4);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(2, fb);
    glDeleteRenderbuffers(2, rb);
    glDeleteProgram(edge);
    glDeleteProgram(whole);
}

static void errors(void) {
    static const char *two = "layout(location = 0) out vec4 a;\nlayout(location = 1) out vec4 b;\nvoid main() { a = b = vec4(0.5); }\n";
    glEnable(GL_BLEND);
    GLuint own = program_of(quad, texel, "multiply"), none = program_of(quad, texel, NULL), pair = program_of(quad, two, "all_equations"), fb, images[2];
    glUseProgram(own);
    glBlendEquationSeparate(GL_MULTIPLY, GL_MULTIPLY);
    ERROR_IS(GL_INVALID_ENUM);
    glBlendEquation(GL_SCREEN);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    ERROR_IS(GL_INVALID_OPERATION);
    glDrawElements(GL_TRIANGLES, 0, GL_UNSIGNED_INT, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glDisable(GL_BLEND);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    NO_ERROR();
    glEnable(GL_BLEND);
    glBlendEquation(GL_MULTIPLY);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    NO_ERROR();
    glUseProgram(none);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    ERROR_IS(GL_INVALID_OPERATION);
    // Two draw buffers.
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    for (int k = 0; k < 2; k++) {
        images[k] = texture_of(GL_RGBA8, NULL);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + (GLenum)k, GL_TEXTURE_2D, images[k], 0);
    }
    const GLenum buffers[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glUseProgram(pair);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    NO_ERROR();
    glDrawBuffers(2, buffers);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    ERROR_IS(GL_INVALID_OPERATION);
    glBlendEquation(GL_FUNC_ADD);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    NO_ERROR();
    equation_of(1, GL_OVERLAY);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    ERROR_IS(GL_INVALID_OPERATION);
    disable_of(GL_BLEND, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    NO_ERROR();
    glDisable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    // The enable of the coherent extension, on from the start.
    EXPECT(glIsEnabled(GL_BLEND_ADVANCED_COHERENT_KHR));
    glDisable(GL_BLEND_ADVANCED_COHERENT_KHR);
    EXPECT(!glIsEnabled(GL_BLEND_ADVANCED_COHERENT_KHR));
    glEnable(GL_BLEND_ADVANCED_COHERENT_KHR);
    // The qualifier is an output's, on its own.
    glDeleteShader(compiled(GL_FRAGMENT_SHADER, "layout(blend_support_screen) in;\nvoid main() {}\n", NULL, 0));
    glDeleteShader(compiled(GL_FRAGMENT_SHADER, "layout(blend_support_screen) out vec4 color;\nvoid main() { color = vec4(1.0); }\n", NULL, 0));
    glDeleteShader(compiled(GL_FRAGMENT_SHADER, "layout(blend_support_other) out;\nvoid main() {}\n", NULL, 0));
    NO_ERROR();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (desktop) {
        // Color output 0 to two buffers.
        const GLenum both = 0x408 /* GL_FRONT_AND_BACK */, back = GL_BACK;
        void (*draw_buffer)(GLenum) = (void (*)(GLenum))eglGetProcAddress("glDrawBuffer");
        EXPECT(draw_buffer);
        glEnable(GL_BLEND);
        glBlendEquation(GL_MULTIPLY);
        glUseProgram(own);
        draw_buffer(both);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        ERROR_IS(GL_INVALID_OPERATION);
        draw_buffer(back);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        NO_ERROR();
        glDisable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        // The shader enables the extension to name an equation.
        const char *bare = "#version 460 core\nlayout(blend_support_multiply) out;\nvoid main() {}\n";
        GLuint shader = glCreateShader(GL_FRAGMENT_SHADER);
        GLint good = 1;
        glShaderSource(shader, 1, &bare, NULL);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
        EXPECT(!good);
        glDeleteShader(shader);
    }
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(2, images);
    glDeleteProgram(own);
    glDeleteProgram(none);
    glDeleteProgram(pair);
}

int main(void) {
    const char *target = getenv("TEZHIP_GL_TARGET");
    const int metal = !target || strcmp(target, "vulkan");
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted_config[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT | EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    const EGLint surface_attributes[] = {EGL_WIDTH, SIDE, EGL_HEIGHT, SIDE, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted_config, &config, 1, &found) && found == 1);
    EGLSurface surface = eglCreatePbufferSurface(display, config, surface_attributes);
    for (int pass = 0; pass < 3; pass++) {
        desktop = pass == 2;
        minor = desktop ? 6 : pass + 1;
        EXPECT(eglBindAPI(desktop ? EGL_OPENGL_API : EGL_OPENGL_ES_API));
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, desktop ? 4 : 3, EGL_CONTEXT_MINOR_VERSION, minor, EGL_NONE};
        EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
        EXPECT(context != EGL_NO_CONTEXT);
        EXPECT(eglMakeCurrent(display, surface, surface, context));
        GLuint array = 0;
        if (desktop) { glGenVertexArrays(1, &array); glBindVertexArray(array); }
        barrier = (PFNGLBLENDBARRIERKHRPROC)eglGetProcAddress("glBlendBarrierKHR");
        equation_of = (PFNGLBLENDEQUATIONIEXTPROC)eglGetProcAddress(desktop ? "glBlendEquationi" : "glBlendEquationiEXT");
        enable_of = (PFNGLENABLEIEXTPROC)eglGetProcAddress(desktop ? "glEnablei" : "glEnableiEXT");
        disable_of = (PFNGLDISABLEIEXTPROC)eglGetProcAddress(desktop ? "glDisablei" : "glDisableiEXT");
        EXPECT(barrier && equation_of && enable_of && disable_of);
        EXPECT(lists("GL_KHR_blend_equation_advanced") == metal && lists("GL_KHR_blend_equation_advanced_coherent") == metal);
        glViewport(0, 0, SIDE, SIDE);
        if (metal) {
            functions();
            overlapping();
            samples();
            errors();
        } else {
            glBlendEquation(GL_MULTIPLY);
            ERROR_IS(GL_INVALID_ENUM);
            barrier();
            ERROR_IS(GL_INVALID_OPERATION);
        }
        NO_ERROR();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
    }
    eglTerminate(display);
    puts(metal ? "the advanced blend equations match, in order and a sample each" : "the advanced blend equations are refused");
    return 0;
}
