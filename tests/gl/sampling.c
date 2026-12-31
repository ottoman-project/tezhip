// Tezhip's GL ES 2.0 textures in draws, every pixel checked: a 4x4 quad
// whose pixel centers fall on texel centers, so each pixel reads one texel. Formats through their swizzles
// (RGBA, RGB's alpha 1, LUMINANCE, ALPHA, LUMINANCE_ALPHA); wraps (REPEAT, MIRRORED_REPEAT,
// CLAMP_TO_EDGE) and a linear filter's midpoint; incomplete textures reading (0, 0, 0, 1); glGenerateMipmap,
// its level read through a bias; non-power-of-two textures (GL_OES_texture_npot); cube faces; units;
// a vertex stage sampling; an upload between two draws; sampler types conflicting on one unit; minification
// without mipmaps beside a linear magnification filter; structs of samplers as function parameters; ETC1 textures
// (GL_OES_compressed_ETC1_RGB8_texture) against a decoder here.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define W 4
#define H 4

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

static GLuint link(const char *vs_text, const char *fs_text) {
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &vs_text, NULL);
    glShaderSource(fs, 1, &fs_text, NULL);
    glCompileShader(vs);
    glCompileShader(fs);
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "p");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[2048];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    return program;
}

// Draws the full quad and checks every pixel against `expected` (row 0 at the bottom).
#define check(expected) check_at(__LINE__, expected)
static void check_at(int line, const uint32_t *expected) {
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    uint32_t got[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, error); exit(1); }
    for (int i = 0; i < W * H; i++)
        if (got[i] != expected[i]) {
            fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % W, i / W, got[i], expected[i]);
            exit(1);
        }
}

static void all(uint32_t *expected, uint32_t color) { for (int i = 0; i < W * H; i++) expected[i] = color; }

// An ETC1 block's texel (x, y) (GL_OES_compressed_ETC1_RGB8_texture; the Khronos Data Format Specification): 64
// bits, the first byte the most significant, the texel pixel 4x + y; individual or differential mode.
static uint32_t etc1_texel(const uint8_t *b, int x, int y) {
    uint64_t v = 0;
    for (int k = 0; k < 8; ++k) v = v << 8 | b[k];
    const int k = 4 * x + y, index = (int)((v >> (16 + k)) & 1) << 1 | (int)((v >> k) & 1);
    const int second = (v >> 32) & 1 ? y >= 2 : x >= 2, differential = (int)((v >> 33) & 1);
    static const int tables[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
    const int table = (int)((v >> (second ? 34 : 37)) & 7);
    const int modifiers[4] = {tables[table][0], tables[table][1], -tables[table][0], -tables[table][1]};
    unsigned out[3];
    for (int c = 0; c < 3; ++c) {
        const int at = 63 - 8 * c;
        int base;
        if (!differential) {
            const int four = (int)((v >> (second ? at - 7 : at - 3)) & 15);
            base = four << 4 | four;
        } else {
            int five = (int)((v >> (at - 4)) & 31);
            if (second) { int delta = (int)((v >> (at - 7)) & 7); five += delta >= 4 ? delta - 8 : delta; }
            base = five << 3 | five >> 2;
        }
        const int value = base + modifiers[index];
        out[c] = (unsigned)(value < 0 ? 0 : value > 255 ? 255 : value);
    }
    return rgba(out[0], out[1], out[2], 255);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint any[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, any, &config, 1, &count) && count == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    EXPECT(strstr((const char *)glGetString(GL_EXTENSIONS), "GL_OES_texture_npot") != NULL);

    // The quad: uv (0, 0) at the lower left to (scale, scale) at the upper right.
    const char *vs_text =
        "attribute vec2 p;\nuniform float scale;\nvarying vec2 uv;\n"
        "void main() { uv = (p * 0.5 + 0.5) * scale; gl_Position = vec4(p, 0.0, 1.0); }\n";
    const char *fs_text =
        "precision mediump float;\nuniform sampler2D tex;\nuniform float bias;\nvarying vec2 uv;\n"
        "void main() { gl_FragColor = texture2D(tex, uv, bias); }\n";
    GLuint program = link(vs_text, fs_text);
    glUseProgram(program);
    GLint scale = glGetUniformLocation(program, "scale");
    GLint bias = glGetUniformLocation(program, "bias");
    glUniform1f(scale, 1);
    const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    uint32_t expected[W * H];

    // Incomplete (only level 0 under the default mipmapped filter): (0, 0, 0, 1).
    GLuint tex[4];
    glGenTextures(4, tex);
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    uint32_t texels[W * H];
    for (int i = 0; i < W * H; i++) texels[i] = rgba((unsigned)(i * 16), (unsigned)(255 - i * 16), (unsigned)(i * 3), (unsigned)(100 + i));
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    all(expected, rgba(0, 0, 0, 255));
    check(expected);
    // NEAREST: each pixel its texel.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    check(texels);

    // Minified by 1.5 with GL_NEAREST beside a GL_LINEAR magnification filter: each pixel the texel its center
    // falls in. A sampler without mipmaps still minifies (magnifying here would blend neighbors).
    GLuint minified;
    glGenTextures(1, &minified);
    glBindTexture(GL_TEXTURE_2D, minified);
    uint32_t big[64];
    for (int i = 0; i < 64; i++) big[i] = rgba((unsigned)(i * 4), (unsigned)(255 - i * 3), (unsigned)(i % 8 * 30), 255);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, big);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glUniform1f(scale, 0.75f);
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) expected[j * W + i] = big[(int)((j + 0.5) * 1.5) * 8 + (int)((i + 0.5) * 1.5)];
    check(expected);
    glUniform1f(scale, 1);
    glBindTexture(GL_TEXTURE_2D, tex[0]);

    // Formats through their swizzles.
    uint8_t bytes[W * H * 3];
    for (int i = 0; i < W * H * 3; i++) bytes[i] = (uint8_t)(7 + i * 5);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, W, H, 0, GL_RGB, GL_UNSIGNED_BYTE, bytes);
    for (int i = 0; i < W * H; i++) expected[i] = rgba(bytes[3 * i], bytes[3 * i + 1], bytes[3 * i + 2], 255);
    check(expected);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, W, H, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, bytes);
    for (int i = 0; i < W * H; i++) expected[i] = rgba(bytes[i], bytes[i], bytes[i], 255);
    check(expected);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, W, H, 0, GL_ALPHA, GL_UNSIGNED_BYTE, bytes);
    for (int i = 0; i < W * H; i++) expected[i] = rgba(0, 0, 0, bytes[i]);
    check(expected);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE_ALPHA, W, H, 0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, bytes);
    for (int i = 0; i < W * H; i++) expected[i] = rgba(bytes[2 * i], bytes[2 * i], bytes[2 * i], bytes[2 * i + 1]);
    check(expected);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    // Wraps: a 2x2 texture over uv [0, 2): REPEAT, MIRRORED_REPEAT, CLAMP_TO_EDGE.
    const uint32_t two[4] = {rgba(255, 0, 0, 255), rgba(0, 255, 0, 255), rgba(0, 0, 255, 255), rgba(255, 255, 255, 255)};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, two);
    glUniform1f(scale, 2);
    // uv at pixel i: (i + 0.5) / 4 * 2 = 0.25, 0.75, 1.25, 1.75; texel floor(uv * 2) = 0, 1, 2, 3.
    const int repeat[4] = {0, 1, 0, 1}, mirror[4] = {0, 1, 1, 0}, clamp[4] = {0, 1, 1, 1};
    const GLenum wraps[3] = {GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE};
    const int *maps[3] = {repeat, mirror, clamp};
    for (int w = 0; w < 3; w++) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)wraps[w]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)wraps[w]);
        for (int j = 0; j < H; j++)
            for (int i = 0; i < W; i++) expected[j * W + i] = two[maps[w][j] * 2 + maps[w][i]];
        check(expected);
    }
    glUniform1f(scale, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // LINEAR magnifying a 2x1 texture, clamped at its edges: weights of the second texel exact in quarters.
    const uint32_t ramp[2] = {rgba(0, 0, 0, 255), rgba(0x80, 0x40, 0x20, 255)};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, ramp);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    // uv.x at pixel i: 0.125, 0.375, 0.625, 0.875 over 2 texels (centers 0.25, 0.75): weights 0, 0.25, 0.75, 1
    // of the second texel (clamped at the edges).
    const unsigned weights[4][3] = {{0, 0, 0}, {0x20, 0x10, 0x08}, {0x60, 0x30, 0x18}, {0x80, 0x40, 0x20}};
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) expected[j * W + i] = rgba(weights[i][0], weights[i][1], weights[i][2], 255);
    check(expected);

    // glGenerateMipmap: a 4x4 level 0 of four 2x2 blocks, level 1 their averages, level 2 the average of all.
    // A large bias reads the last level under NEAREST_MIPMAP_NEAREST.
    glBindTexture(GL_TEXTURE_2D, tex[1]);
    uint32_t blocks[16];
    const unsigned quarter[4] = {0x00, 0x40, 0x80, 0xc0};
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
            unsigned q = quarter[(j / 2) * 2 + i / 2];
            blocks[j * 4 + i] = rgba(q, 255 - q, 0x20, 255);
        }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, blocks);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    all(expected, rgba(0, 0, 0, 255));
    check(expected);                                 // incomplete before
    glGenerateMipmap(GL_TEXTURE_2D);
    EXPECT(glGetError() == GL_NO_ERROR);
    check(blocks);                                   // level 0 as it was
    glUniform1f(bias, 8);
    all(expected, rgba(0x60, 0x9f, 0x20, 255));
    check(expected);
    glUniform1f(bias, 0);
    // A non-power-of-two texture with mipmaps and REPEAT is complete (GL_OES_texture_npot).
    glBindTexture(GL_TEXTURE_2D, tex[2]);
    uint32_t odd[9];
    for (int i = 0; i < 9; i++) odd[i] = rgba(200, 100, 50, 255);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 3, 3, 0, GL_RGBA, GL_UNSIGNED_BYTE, odd);
    glGenerateMipmap(GL_TEXTURE_2D);
    all(expected, rgba(200, 100, 50, 255));
    check(expected);

    // An upload between two draws: each reads its own texels.
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 2, H);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    uint32_t solid[W * H];
    all(solid, rgba(9, 8, 7, 6));
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, solid);
    glScissor(2, 0, 2, H);
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) expected[j * W + i] = i < 2 ? texels[j * W + i] : rgba(9, 8, 7, 6);
    check(expected);
    glDisable(GL_SCISSOR_TEST);

    // Two textures in one pass, the program and pipeline the same: each draw reads its own.
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 2, H);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindTexture(GL_TEXTURE_2D, tex[1]);
    glScissor(2, 0, 2, H);
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) expected[j * W + i] = i < 2 ? rgba(9, 8, 7, 6) : blocks[j * W + i];
    check(expected);
    glDisable(GL_SCISSOR_TEST);
    glBindTexture(GL_TEXTURE_2D, tex[0]);

    // Units: the sampler on unit 3.
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, tex[1]);
    glUniform1i(glGetUniformLocation(program, "tex"), 3);
    glActiveTexture(GL_TEXTURE0);
    check(blocks);
    glUniform1i(glGetUniformLocation(program, "tex"), 0);

    // A cube: each face its color, read by direction.
    const char *cube_fs =
        "precision mediump float;\nuniform samplerCube cube;\nuniform vec3 dir;\nvarying vec2 uv;\n"
        "void main() { gl_FragColor = textureCube(cube, dir); }\n";
    GLuint cube_program = link(vs_text, cube_fs);
    glUseProgram(cube_program);
    glUniform1f(glGetUniformLocation(cube_program, "scale"), 1);
    glBindTexture(GL_TEXTURE_CUBE_MAP, tex[3]);
    for (int f = 0; f < 6; f++) {
        uint32_t face[4];
        for (int i = 0; i < 4; i++) face[i] = rgba(40u * (unsigned)f, 255 - 40u * (unsigned)f, 77, 255);
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, face);
    }
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    const float dirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (int f = 0; f < 6; f++) {
        glUniform3f(glGetUniformLocation(cube_program, "dir"), dirs[f][0], dirs[f][1], dirs[f][2]);
        all(expected, rgba(40u * (unsigned)f, 255 - 40u * (unsigned)f, 77, 255));
        check(expected);
    }
    // A 2D sampler and a cube sampler on one unit: the draw is an error.
    const char *both_fs =
        "precision mediump float;\nuniform sampler2D tex;\nuniform samplerCube cube;\nvarying vec2 uv;\n"
        "void main() { gl_FragColor = texture2D(tex, uv) + textureCube(cube, vec3(1.0, 0.0, 0.0)); }\n";
    GLuint both = link(vs_text, both_fs);
    glUseProgram(both);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glUniform1i(glGetUniformLocation(both, "cube"), 1);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_CUBE_MAP, tex[3]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glUniform1f(glGetUniformLocation(both, "scale"), 1);
    for (int i = 0; i < W * H; i++) {
        uint32_t t = rgba(9, 8, 7, 6), k = rgba(0, 255, 77, 255);
        unsigned r = (t & 255) + (k & 255), g = ((t >> 8) & 255) + ((k >> 8) & 255), b = ((t >> 16) & 255) + ((k >> 16) & 255);
        unsigned a = (t >> 24) + (k >> 24);
        expected[i] = rgba(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b, a > 255 ? 255 : a);
    }
    check(expected);

    // A vertex stage sampling (implicitly level 0): each corner's color from a 2x2 texture, flat as a
    // whole-quad color when all four agree.
    const char *vertex_sampling =
        "attribute vec2 p;\nuniform sampler2D tex;\nvarying vec4 color;\n"
        "void main() { color = texture2D(tex, vec2(0.25, 0.25)); gl_Position = vec4(p, 0.0, 1.0); }\n";
    const char *color_fs = "precision mediump float;\nvarying vec4 color;\nvoid main() { gl_FragColor = color; }\n";
    GLuint vertex_program = link(vertex_sampling, color_fs);
    glUseProgram(vertex_program);
    glBindTexture(GL_TEXTURE_2D, tex[1]);           // its level 0's lower-left texel: (0x00, 0xff, 0x20)
    all(expected, rgba(0, 255, 0x20, 255));
    check(expected);

    // Structs holding samplers as parameters: each call reads the sampler its argument names (s[0].t on unit 0,
    // s[1].t on unit 1).
    const char *struct_fs =
        "precision mediump float;\nstruct S { sampler2D t; vec2 at; };\nuniform S s[2];\nvarying vec2 uv;\n"
        "vec4 pick(S x) { return texture2D(x.t, x.at); }\n"
        "void main() { gl_FragColor = vec4(pick(s[0]).r, pick(s[1]).g, 0.0, 1.0); }\n";
    GLuint struct_program = link(vs_text, struct_fs);
    glUseProgram(struct_program);
    GLuint solids[2];
    glGenTextures(2, solids);
    const uint32_t solid_colors[2] = {rgba(200, 10, 0, 255), rgba(20, 150, 0, 255)};
    for (int k = 0; k < 2; k++) {
        glActiveTexture(GL_TEXTURE0 + k);
        glBindTexture(GL_TEXTURE_2D, solids[k]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &solid_colors[k]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    }
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(glGetUniformLocation(struct_program, "s[0].t"), 0);
    glUniform1i(glGetUniformLocation(struct_program, "s[1].t"), 1);
    glUniform2f(glGetUniformLocation(struct_program, "s[0].at"), 0.5f, 0.5f);
    glUniform2f(glGetUniformLocation(struct_program, "s[1].at"), 0.5f, 0.5f);
    glUniform1f(glGetUniformLocation(struct_program, "scale"), 1);
    all(expected, rgba(200, 150, 0, 255));
    check(expected);
    // An array of them passed whole, its second element active but never sampled (dEQP-GLES2's
    // sampler_in_array_function_arg): no stage reads its binding.
    const char *array_fs =
        "precision mediump float;\nstruct S { sampler2D t; };\nuniform S s[2];\nvarying vec2 uv;\n"
        "vec4 first(S x[2]) { return texture2D(x[0].t, vec2(0.5)); }\n"
        "void main() { gl_FragColor = first(s); }\n";
    GLuint array_program = link(vs_text, array_fs);
    glUseProgram(array_program);
    glUniform1i(glGetUniformLocation(array_program, "s[0].t"), 1);
    glUniform1i(glGetUniformLocation(array_program, "s[1].t"), 0);
    glUniform1f(glGetUniformLocation(array_program, "scale"), 1);
    all(expected, rgba(20, 150, 0, 255));
    check(expected);

    // ETC1 (GL_OES_compressed_ETC1_RGB8_texture, ETC2 RGB8 blocks on the target): a block in individual mode and
    // one in differential mode, each a 4x4 texture read texel for texel; level 0's rows are the block's rows.
    EXPECT(strstr((const char *)glGetString(GL_EXTENSIONS), "GL_OES_compressed_ETC1_RGB8_texture") != NULL);
    GLint compressed_count = 0, compressed_format = 0;
    glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &compressed_count);
    glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, &compressed_format);
    EXPECT(compressed_count == 1 && compressed_format == 0x8D64);
    static const uint8_t etc1_blocks[2][8] = {{0x8c, 0x37, 0xe2, 0x75, 0x5a, 0xc3, 0x0f, 0x96},
                                              {0xa6, 0x53, 0xcc, 0xc6, 0x3c, 0xa5, 0x69, 0xf0}};
    glUseProgram(program);
    glUniform1f(scale, 1);
    glUniform1f(bias, 0);
    glActiveTexture(GL_TEXTURE0);
    GLuint etc1;
    glGenTextures(1, &etc1);
    glBindTexture(GL_TEXTURE_2D, etc1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (int b = 0; b < 2; b++) {
        glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x8D64, 4, 4, 0, 8, etc1_blocks[b]);
        EXPECT(glGetError() == GL_NO_ERROR);
        for (int j = 0; j < H; j++)
            for (int i = 0; i < W; i++) expected[j * W + i] = etc1_texel(etc1_blocks[b], i, j);
        check(expected);
    }
    // A size other than the blocks' is GL_INVALID_VALUE; ETC1 takes no sub-image nor mipmaps made from it; a
    // framebuffer object does not render to it.
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x8D64, 4, 4, 0, 16, etc1_blocks[0]);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, 0x8D64, 8, etc1_blocks[0]);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glGenerateMipmap(GL_TEXTURE_2D);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    GLuint etc1_framebuffer;
    glGenFramebuffers(1, &etc1_framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, etc1_framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, etc1, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &etc1_framebuffer);
    glDeleteTextures(1, &etc1);
    EXPECT(glGetError() == GL_NO_ERROR);

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, context) && eglDestroySurface(display, surface) && eglTerminate(display));
    printf("gl sampling: ok\n");
    return 0;
}
