// Tezhip's 3D and 2D array textures, in an ES 3.0 context, every
// pixel checked against values computed here: each case draws a level's texels of one layer or slice a pixel each
// (texelFetch), or samples it. 2D arrays and 3D textures from glTexImage3D, a box replaced by glTexSubImage3D, immutable
// storage (glTexStorage3D) and its errors, the unpack image height and skipped images, a 2D array of depths read by a
// shadow sampler, a 3D texture's wrap R and filtering across slices, mipmaps of both (a 3D level the average of the eight
// texels below it), the read framebuffer copied into a layer and a slice, and an ES 2.0 context refusing them.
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

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

static void check(int w, int h, const uint32_t *expected, int line) {
    glViewport(0, 0, w, h);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    uint32_t got[W * H];
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum e = glGetError();
    if (e != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, e); exit(1); }
    for (int i = 0; i < w * h; i++)
        if (got[i] != expected[i]) {
            fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % w, i / w, got[i], expected[i]);
            exit(1);
        }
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
    return program;
}

// Fetches of layer (or slice) `at` of level `lod`.
static const char *array_fetch =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler2DArray t;\n"
    "uniform int at;\n"
    "uniform int lod;\n"
    "out vec4 color;\n"
    "void main() { color = texelFetch(t, ivec3(ivec2(gl_FragCoord.xy), at), lod); }\n";
static const char *volume_fetch =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler3D t;\n"
    "uniform int at;\n"
    "uniform int lod;\n"
    "out vec4 color;\n"
    "void main() { color = texelFetch(t, ivec3(ivec2(gl_FragCoord.xy), at), lod); }\n";
// A 3D texture sampled at texel centers in x and y and at depth `z`.
static const char *volume_sample =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler3D t;\n"
    "uniform float z;\n"
    "uniform vec2 size;\n"
    "out vec4 color;\n"
    "void main() { color = texture(t, vec3(gl_FragCoord.xy / size, z)); }\n";
// A 2D array of depths compared with `ref` at each texel of layer `at`.
static const char *array_shadow =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform highp sampler2DArrayShadow t;\n"
    "uniform float at;\n"
    "uniform float ref;\n"
    "uniform vec2 size;\n"
    "out vec4 color;\n"
    "void main() { color = vec4(texture(t, vec4(gl_FragCoord.xy / size, at, ref))); }\n";

static GLuint p_array, p_volume, p_sample, p_shadow;

static void fetch(GLuint p, int at, int lod) {
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "t"), 0);
    glUniform1i(glGetUniformLocation(p, "at"), at);
    glUniform1i(glGetUniformLocation(p, "lod"), lod);
}

static GLuint texture_of(GLenum target) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(target, t);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

// Texel (x, y, z) of a 4x2x3 box's colors.
static uint32_t box_color(int x, int y, int z) { return rgba(10 + 30u * (unsigned)x, 20 + 50u * (unsigned)y, 40 + 60u * (unsigned)z, 255 - 10u * (unsigned)(x + y)); }

static void boxes(void) {
    uint32_t box[24], expected[8];
    for (int z = 0; z < 3; z++)
        for (int y = 0; y < 2; y++)
            for (int x = 0; x < 4; x++) box[z * 8 + y * 4 + x] = box_color(x, y, z);
    // A 2D array and a 3D texture of the same texels, each layer or slice read back.
    for (int kind = 0; kind < 2; kind++) {
        GLenum target = kind == 0 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_3D;
        GLuint t = texture_of(target);
        glTexImage3D(target, 0, GL_RGBA8, 4, 2, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, box);
        NO_ERROR();
        for (int z = 0; z < 3; z++) {
            fetch(kind == 0 ? p_array : p_volume, z, 0);
            check(4, 2, box + z * 8, __LINE__);
        }
        // A box replaced: texels (1..2, 1, 1..2).
        uint32_t patch[4] = {rgba(1, 2, 3, 4), rgba(5, 6, 7, 8), rgba(9, 10, 11, 12), rgba(13, 14, 15, 16)};
        glTexSubImage3D(target, 0, 1, 1, 1, 2, 1, 2, GL_RGBA, GL_UNSIGNED_BYTE, patch);
        for (int z = 1; z < 3; z++) {
            memcpy(expected, box + z * 8, sizeof expected);
            expected[4 + 1] = patch[(z - 1) * 2];
            expected[4 + 2] = patch[(z - 1) * 2 + 1];
            fetch(kind == 0 ? p_array : p_volume, z, 0);
            check(4, 2, expected, __LINE__);
        }
        GLint value = 0;
        glGetIntegerv(kind == 0 ? GL_TEXTURE_BINDING_2D_ARRAY : GL_TEXTURE_BINDING_3D, &value); EXPECT(value == (GLint)t);
        glDeleteTextures(1, &t);
    }
    // The unpack image height and skipped images: images of 3 rows (one spare), the first image skipped.
    uint32_t padded[4 * 3 * 4];
    for (int z = 0; z < 4; z++)
        for (int y = 0; y < 3; y++)
            for (int x = 0; x < 4; x++) padded[z * 12 + y * 4 + x] = y < 2 && z > 0 ? box_color(x, y, z - 1) : rgba(255, 0, 255, 255);
    glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 3);
    glPixelStorei(GL_UNPACK_SKIP_IMAGES, 1);
    GLuint t = texture_of(GL_TEXTURE_3D);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 4, 2, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, padded);
    for (int z = 0; z < 3; z++) {
        fetch(p_volume, z, 0);
        check(4, 2, box + z * 8, __LINE__);
    }
    GLint value = 0;
    glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT, &value); EXPECT(value == 3);
    glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
    glPixelStorei(GL_UNPACK_SKIP_IMAGES, 0);
    // Wrap R and filtering across slices: z of 1/2 between slices 1 and 2 (their blue 100 and 160 averaged, 130; red and
    // green alike), beyond the last slice clamped or repeated.
    glUseProgram(p_sample);
    glUniform1i(glGetUniformLocation(p_sample, "t"), 0);
    glUniform2f(glGetUniformLocation(p_sample, "size"), 4, 2);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glUniform1f(glGetUniformLocation(p_sample, "z"), 5.0f / 6);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 4; x++) expected[y * 4 + x] = box_color(x, y, 2);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    check(4, 2, expected, __LINE__);
    glUniform1f(glGetUniformLocation(p_sample, "z"), 1.0f + 1.0f / 6);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 4; x++) expected[y * 4 + x] = box_color(x, y, 2);
    check(4, 2, expected, __LINE__);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 4; x++) expected[y * 4 + x] = box_color(x, y, 0);
    check(4, 2, expected, __LINE__);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glUniform1f(glGetUniformLocation(p_sample, "z"), 2.0f / 3);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 4; x++) {
            uint32_t a = box_color(x, y, 1), b = box_color(x, y, 2);
            expected[y * 4 + x] = rgba(((a & 255) + (b & 255)) / 2, (((a >> 8) & 255) + ((b >> 8) & 255)) / 2, (((a >> 16) & 255) + ((b >> 16) & 255)) / 2,
                ((a >> 24) + (b >> 24)) / 2);
        }
    check(4, 2, expected, __LINE__);
    glDeleteTextures(1, &t);
    NO_ERROR();
}

static void storage_and_mipmaps(void) {
    uint32_t expected[8];
    // glTexStorage3D: a 2D array of 2 levels and 3 layers, written by layers; its errors.
    GLuint t = texture_of(GL_TEXTURE_2D_ARRAY);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 2, GL_RGBA8, 4, 2, 3);
    uint32_t layer[8];
    for (int z = 0; z < 3; z++) {
        for (int i = 0; i < 8; i++) layer[i] = rgba(50u * (unsigned)z, (unsigned)i * 20, 7, 255);
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, z, 4, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, layer);
    }
    for (int z = 0; z < 3; z++) {
        for (int i = 0; i < 8; i++) expected[i] = rgba(50u * (unsigned)z, (unsigned)i * 20, 7, 255);
        fetch(p_array, z, 0);
        check(4, 2, expected, __LINE__);
    }
    GLint value = 0;
    glGetTexParameteriv(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_IMMUTABLE_LEVELS, &value); EXPECT(value == 2);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 4, 2, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    // Mipmaps of each layer: level 1 (2x1) of a layer of one color is that color.
    for (int z = 0; z < 3; z++) {
        for (int i = 0; i < 8; i++) layer[i] = rgba(40u * (unsigned)z + 8, 100, 200, 255);
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, z, 4, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, layer);
    }
    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    NO_ERROR();
    for (int z = 0; z < 3; z++) {
        expected[0] = expected[1] = rgba(40u * (unsigned)z + 8, 100, 200, 255);
        fetch(p_array, z, 1);
        check(2, 1, expected, __LINE__);
    }
    glDeleteTextures(1, &t);
    t = texture_of(GL_TEXTURE_3D);
    glTexStorage3D(GL_TEXTURE_3D, 1, GL_DEPTH_COMPONENT16, 2, 2, 2);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_DEPTH_COMPONENT32F, 2, 2, 2, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexStorage3D(GL_TEXTURE_3D, 3, GL_RGBA8, 2, 2, 2);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 4096, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    // 3D mipmaps: level 1 (1x1x1) of a 2x2x2 level the average of its eight texels (each a multiple of 8, so exact).
    uint32_t cube[8];
    unsigned sum[4] = {0, 0, 0, 0};
    for (int i = 0; i < 8; i++) {
        unsigned c[4] = {8u * (unsigned)i + 8, 64u - 8u * (unsigned)i, 16u * (unsigned)(i % 4) + 16, 200u + 8u * (unsigned)(i % 2)};
        cube[i] = rgba(c[0], c[1], c[2], c[3]);
        for (int k = 0; k < 4; k++) sum[k] += c[k];
    }
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 2, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, cube);
    glGenerateMipmap(GL_TEXTURE_3D);
    NO_ERROR();
    expected[0] = rgba(sum[0] / 8, sum[1] / 8, sum[2] / 8, sum[3] / 8);
    fetch(p_volume, 0, 1);
    const char *target = getenv("TEZHIP_GL_TARGET");
    if (target != NULL && strcmp(target, "vulkan") == 0) {
        // Host Vulkan (MoltenVK) blits a 3D level from one source slice, its four texels averaged, not across slices (a
        // recorded deviation): either slice's average.
        glViewport(0, 0, 1, 1);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        uint32_t got = 0;
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &got);
        int matched = got == expected[0];
        for (int z = 0; z < 2; z++) {
            unsigned s4[4] = {0, 0, 0, 0};
            for (int i = 4 * z; i < 4 * z + 4; i++)
                for (int k = 0; k < 4; k++) s4[k] += (cube[i] >> (8 * k)) & 255;
            if (got == rgba(s4[0] / 4, s4[1] / 4, s4[2] / 4, s4[3] / 4)) matched = 1;
        }
        if (!matched) { fprintf(stderr, "line %d: 3D mipmap %08x\n", __LINE__, got); exit(1); }
        if (got != expected[0]) puts("gl_texture_arrays: host Vulkan's 3D mipmap took one slice (recorded)");
    } else {
        check(1, 1, expected, __LINE__);
    }
    glDeleteTextures(1, &t);
    NO_ERROR();
}

static void depths_and_copies(void) {
    uint32_t expected[8];
    // A 2D array of depths compared with 0.5 (LEQUAL), layer by layer.
    float depths[24];
    for (int i = 0; i < 24; i++) depths[i] = (float)((i * 5) % 11) / 10.0f;
    GLuint t = texture_of(GL_TEXTURE_2D_ARRAY);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT32F, 4, 2, 3, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glUseProgram(p_shadow);
    glUniform1i(glGetUniformLocation(p_shadow, "t"), 0);
    glUniform2f(glGetUniformLocation(p_shadow, "size"), 4, 2);
    glUniform1f(glGetUniformLocation(p_shadow, "ref"), 0.45f);
    for (int z = 0; z < 3; z++) {
        glUniform1f(glGetUniformLocation(p_shadow, "at"), (float)z);
        for (int i = 0; i < 8; i++) { unsigned v = 0.45f <= depths[z * 8 + i] ? 255 : 0; expected[i] = rgba(v, v, v, v); }
        check(4, 2, expected, __LINE__);
    }
    glDeleteTextures(1, &t);
    // The surface (cleared to a color) copied into layer 1 of a 2D array and slice 2 of a 3D texture at (1, 0).
    for (int kind = 0; kind < 2; kind++) {
        GLenum target = kind == 0 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_3D;
        int at = kind == 0 ? 1 : 2;
        uint32_t zero[24];
        memset(zero, 0, sizeof zero);
        t = texture_of(target);
        glTexImage3D(target, 0, GL_RGBA8, 4, 2, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero);
        glViewport(0, 0, W, H);
        glClearColor(0.2f, 0.4f, 0.6f, 0.8f);
        glClear(GL_COLOR_BUFFER_BIT);
        glCopyTexSubImage3D(target, 0, 1, 0, at, 0, 0, 2, 2);
        NO_ERROR();
        for (int i = 0; i < 8; i++) expected[i] = i % 4 == 1 || i % 4 == 2 ? rgba(51, 102, 153, 204) : 0;
        fetch(kind == 0 ? p_array : p_volume, at, 0);
        check(4, 2, expected, __LINE__);
        fetch(kind == 0 ? p_array : p_volume, 0, 0);
        memset(expected, 0, sizeof expected);
        check(4, 2, expected, __LINE__);
        glCopyTexSubImage3D(target, 0, 0, 0, 3, 0, 0, 1, 1);
        EXPECT(glGetError() == GL_INVALID_VALUE);
        glDeleteTextures(1, &t);
    }
    NO_ERROR();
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

    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext old = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(old != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, old));
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA, 1, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    EXPECT(glGetError() == GL_INVALID_OPERATION);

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
    p_array = program_of(array_fetch);
    p_volume = program_of(volume_fetch);
    p_sample = program_of(volume_sample);
    p_shadow = program_of(array_shadow);
    boxes();
    storage_and_mipmaps();
    depths_and_copies();

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_texture_arrays: ok");
    return 0;
}
