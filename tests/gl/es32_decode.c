// sRGB textures read undecoded (GL_EXT_texture_sRGB_decode) in ES 3.0, 3.1 and 3.2
// contexts: the parameter's values, defaults and errors; RGBA8, RGB8, cube, 3D and ASTC textures switched between the two
// readings after they have been drawn; a sampler object's setting over its texture's; texelFetch, by a sampler's own name
// and through a function's parameter, which decodes always, beside a sampler that does not; and mipmaps averaged as stored
// or as linear values. In ES 2.0 the parameter is not one. Then, where it is offered, GL_ANDROID_extension_pack_es31a's
// directive.
#define EGL_EGLEXT_PROTOTYPES 1
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define FAILS(error) EXPECT(glGetError() == (error))
#define N 4

static int linear_of(int stored) {
    const double c = stored / 255.0;
    return (int)lround(255 * (c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4)));
}
static int stored_of(double linear) {
    return (int)lround(255 * (linear < 0.0031308 ? linear * 12.92 : 1.055 * pow(linear, 1 / 2.4) - 0.055));
}

static GLuint shader_of(GLenum type, const char *text) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    GLint compiled = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        fprintf(stderr, "%s\n%s", text, log);
        exit(1);
    }
    return shader;
}

// A program drawing `body`'s color over the target, with samplers a (of `kind`) on unit 0 and b (2D) on unit 1.
static GLuint program_of(const char *kind, const char *functions, const char *body) {
    char text[1024];
    snprintf(text, sizeof text, "#version 300 es\nprecision highp float;\nprecision highp sampler3D;\nuniform %s a;\nuniform sampler2D b;\nout vec4 o;\n%s\n"
        "void main() { %s }\n", kind, functions, body);
    GLuint program = glCreateProgram();
    glAttachShader(program, shader_of(GL_VERTEX_SHADER, "#version 300 es\nvoid main() { gl_Position = vec4(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0, 0.0, 1.0); }\n"));
    glAttachShader(program, shader_of(GL_FRAGMENT_SHADER, text));
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "a"), 0);
    glUniform1i(glGetUniformLocation(program, "b"), 1);
    return program;
}

// Every pixel drawn is `want`, within 1 (a conversion's rounding).
static void draws(GLuint program, const int want[4], int line) {
    uint8_t got[N * N * 4];
    glUseProgram(program);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glReadPixels(0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, got);
    const GLenum error = glGetError();
    if (error) { fprintf(stderr, "line %d: error 0x%x\n", line, error); exit(1); }
    for (int k = 0; k < 4 * N * N; k++)
        if (abs(got[k] - want[k % 4]) > 1) { fprintf(stderr, "line %d: pixel %d component %d: %d, expected %d\n", line, k / 4, k % 4, got[k], want[k % 4]); exit(1); }
}

static void decode(GLenum target, int on) { glTexParameteri(target, GL_TEXTURE_SRGB_DECODE_EXT, on ? GL_DECODE_EXT : GL_SKIP_DECODE_EXT); }

static GLuint texture_on(GLenum target) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(target, t);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

// The bound texture on `target`, read by `program`: decoded, undecoded, decoded again.
static void both(GLuint program, GLenum target, const uint8_t c[4], int line) {
    const int stored[4] = {c[0], c[1], c[2], c[3]}, linear[4] = {linear_of(c[0]), linear_of(c[1]), linear_of(c[2]), c[3]};
    draws(program, linear, line);
    decode(target, 0);
    draws(program, stored, line);
    decode(target, 1);
    draws(program, linear, line);
}

static int lists(const char *name) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (int k = 0; k < count; k++) if (!strcmp((const char *)glGetStringi(GL_EXTENSIONS, (GLuint)k), name)) return 1;
    return 0;
}

static void check_parameters(void) {
    GLint value = 0;
    GLfloat real = 0;
    texture_on(GL_TEXTURE_2D);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, &value);
    EXPECT(value == GL_DECODE_EXT);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, (GLfloat)GL_SKIP_DECODE_EXT);
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, &real);
    EXPECT(real == (GLfloat)GL_SKIP_DECODE_EXT);
    NO_ERROR();
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, GL_NONE);
    FAILS(GL_INVALID_ENUM);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SRGB_DECODE_EXT, &value);
    EXPECT(value == GL_SKIP_DECODE_EXT);
    GLuint sampler = 0;
    glGenSamplers(1, &sampler);
    glGetSamplerParameteriv(sampler, GL_TEXTURE_SRGB_DECODE_EXT, &value);
    EXPECT(value == GL_DECODE_EXT);
    glSamplerParameteri(sampler, GL_TEXTURE_SRGB_DECODE_EXT, 1);
    FAILS(GL_INVALID_ENUM);
    glSamplerParameteri(sampler, GL_TEXTURE_SRGB_DECODE_EXT, GL_SKIP_DECODE_EXT);
    glGetSamplerParameteriv(sampler, GL_TEXTURE_SRGB_DECODE_EXT, &value);
    EXPECT(value == GL_SKIP_DECODE_EXT);
    glDeleteSamplers(1, &sampler);
    NO_ERROR();
}

static void check_context(void) {
    static const uint8_t c[4] = {200, 90, 30, 77}, rgb[4] = {200, 90, 30, 255}, other[4] = {60, 170, 120, 255};
    const int linear[4] = {linear_of(200), linear_of(90), linear_of(30), 77}, stored[4] = {200, 90, 30, 77};
    EXPECT(lists("GL_EXT_texture_sRGB_decode"));
    check_parameters();
    uint8_t texels[N * N * N * 4], three[N * N * 3];
    for (int k = 0; k < N * N * N * 4; k++) texels[k] = c[k % 4];
    for (int k = 0; k < N * N * 3; k++) three[k] = c[k % 3];
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    const GLuint plane = program_of("sampler2D", "", "o = texture(a, vec2(0.5));");

    // RGBA8 (mutable, and kept by its texture when a smaller level is defined later) and immutable, and RGB8.
    glActiveTexture(GL_TEXTURE0);
    const GLuint t = texture_on(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    both(plane, GL_TEXTURE_2D, c, __LINE__);
    texture_on(GL_TEXTURE_2D);
    glTexStorage2D(GL_TEXTURE_2D, 2, GL_SRGB8_ALPHA8, N, N);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    both(plane, GL_TEXTURE_2D, c, __LINE__);
    texture_on(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8, N, N, 0, GL_RGB, GL_UNSIGNED_BYTE, three);
    both(plane, GL_TEXTURE_2D, rgb, __LINE__);
    // A format that is not sRGB reads as it does.
    texture_on(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    decode(GL_TEXTURE_2D, 0);
    draws(plane, stored, __LINE__);

    // A cube map, a 3D texture and an ASTC block of one color (its void extent: 16-bit components).
    texture_on(GL_TEXTURE_CUBE_MAP);
    for (int f = 0; f < 6; f++) glTexImage2D((GLenum)(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f), 0, GL_SRGB8_ALPHA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    both(program_of("samplerCube", "", "o = texture(a, vec3(0.1, 1.0, 0.2));"), GL_TEXTURE_CUBE_MAP, c, __LINE__);
    texture_on(GL_TEXTURE_3D);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_SRGB8_ALPHA8, N, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    both(program_of("sampler3D", "", "o = texture(a, vec3(0.5));"), GL_TEXTURE_3D, c, __LINE__);
    if (lists("GL_KHR_texture_compression_astc_ldr")) {
        const uint8_t block[16] = {0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, c[0], c[0], c[1], c[1], c[2], c[2], c[3], c[3]};
        texture_on(GL_TEXTURE_2D);
        glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR, N, N, 0, sizeof block, block);
        both(plane, GL_TEXTURE_2D, c, __LINE__);
    }

    // A sampler object's setting stands for the texture's.
    GLuint sampler = 0;
    glGenSamplers(1, &sampler);
    glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, t);
    decode(GL_TEXTURE_2D, 0);
    glBindSampler(0, sampler);
    draws(plane, linear, __LINE__);
    glSamplerParameteri(sampler, GL_TEXTURE_SRGB_DECODE_EXT, GL_SKIP_DECODE_EXT);
    decode(GL_TEXTURE_2D, 1);
    draws(plane, stored, __LINE__);
    glBindSampler(0, 0);
    draws(plane, linear, __LINE__);

    // texelFetch decodes whatever the setting, and leaves another sampler of the program its own.
    decode(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1);
    texture_on(GL_TEXTURE_2D);
    uint8_t others[N * N * 4];
    for (int k = 0; k < N * N * 4; k++) others[k] = other[k % 4];
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, others);
    decode(GL_TEXTURE_2D, 0);
    const int mixed[4] = {linear[0], linear[1], other[0], other[1]};
    draws(program_of("sampler2D", "", "o = vec4(texelFetch(a, ivec2(1), 0).rg, texture(b, vec2(0.5)).rg);"), mixed, __LINE__);
    draws(program_of("sampler2D", "", "o = vec4(texelFetchOffset(a, ivec2(1), 0, ivec2(1)).rg, texture(b, vec2(0.5)).rg);"), mixed, __LINE__);
    draws(program_of("sampler2D", "vec4 read(sampler2D s) { return texelFetch(s, ivec2(1), 0); }", "o = vec4(read(a).rg, texture(b, vec2(0.5)).rg);"), mixed, __LINE__);
    const int skipped[4] = {stored[0], stored[1], other[0], other[1]};
    draws(program_of("sampler2D", "vec4 read(sampler2D s) { return texture(s, vec2(0.5)); }", "o = vec4(read(a).rg, texture(b, vec2(0.5)).rg);"), skipped, __LINE__);
    glActiveTexture(GL_TEXTURE0);

    // Mipmaps of columns of 0 and 255: averaged as linear values, 0.5, stored as sRGB; or, undecoded, as stored. Each level
    // read undecoded.
    const GLuint small = program_of("sampler2D", "", "o = textureLod(a, vec2(0.5), 1.0);"), smallest = program_of("sampler2D", "", "o = textureLod(a, vec2(0.5), 2.0);");
    for (int k = 0; k < N * N * 4; k++) texels[k] = k % 4 == 3 || (k / 4) % 2 ? 255 : 0;
    for (int immutable = 0; immutable < 2; immutable++) {
        texture_on(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
        if (immutable) glTexStorage2D(GL_TEXTURE_2D, 3, GL_SRGB8_ALPHA8, N, N);
        if (immutable) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, texels);
        else glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
        const int half = stored_of(0.5), decoded[4] = {half, half, half, 255}, kept[4] = {128, 128, 128, 255};
        glGenerateMipmap(GL_TEXTURE_2D);
        decode(GL_TEXTURE_2D, 0);
        draws(small, decoded, __LINE__);
        draws(smallest, decoded, __LINE__);
        glGenerateMipmap(GL_TEXTURE_2D);
        draws(small, kept, __LINE__);
        draws(smallest, kept, __LINE__);
    }

    if (lists("GL_ANDROID_extension_pack_es31a"))
        shader_of(GL_FRAGMENT_SHADER, "#version 310 es\n#extension GL_ANDROID_extension_pack_es31a : require\nprecision highp float;\n"
            "uniform highp samplerCubeArray s;\nuniform highp samplerBuffer t;\nin Block { vec4 v; } i;\nout vec4 o;\n"
            "void main() { precise float f = fma(i.v.x, 2.0, float(gl_SampleID)); o = texture(s, i.v) * f * texelFetch(t, 1) * float(GL_ANDROID_extension_pack_es31a); }\n");
    NO_ERROR();
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    const EGLint size[] = {EGL_WIDTH, N, EGL_HEIGHT, N, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    for (EGLint minor = 0; minor <= 2; minor++) {
        const EGLint attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_MINOR_VERSION_KHR, minor, EGL_NONE};
        EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
        EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
        glViewport(0, 0, N, N);
        check_context();
        EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) && eglDestroyContext(display, context));
    }
    const EGLint old[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, old);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    texture_on(GL_TEXTURE_2D);
    decode(GL_TEXTURE_2D, 0);
    FAILS(GL_INVALID_ENUM);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) && eglTerminate(display));
    puts("gl_es32_decode: ok");
    return 0;
}
