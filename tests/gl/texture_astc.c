// Tezhip's ASTC textures (GL_KHR_texture_compression_astc_ldr) in an ES 3.1 context, then a GL 4.6 core one: each of the
// fourteen block sizes, linear and sRGB, in blocks of one color (LDR void-extent blocks, a color of their own each), so that
// every texel read tells which block it came from. dEQP's texture.compressed.astc checks the blocks' decoding; this checks
// where blocks land: two levels of sizes no block size divides, boxes replaced inside and at the edges, a 2D array, immutable
// storage, copies between ASTC images and from RGBA32UI texels (glCopyImageSubDataEXT), the sizes answered, and the errors.
#define EGL_EGLEXT_PROTOTYPES 1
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
#define FAILS(error) EXPECT(glGetError() == (error))
#define W 41
#define H 31

static const int sizes[14][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};
static int bw, bh, srgb;      // the format at hand
static GLenum format;
static int desktop;          // the context is GL 4.6 core

static int blocks_of(int size, int block) { return (size + block - 1) / block; }

// The block of color `n` (a byte a component, repeated to 16 bits): a void extent without coordinates, in the LDR profile.
static void color_of(int n, uint8_t c[4]) {
    c[0] = (uint8_t)(n * 37 + 11), c[1] = (uint8_t)(n * 91 + 5), c[2] = (uint8_t)(255 - n * 23), c[3] = (uint8_t)(n * 59 + 3);
}
static void block_of(int n, uint8_t *out) {
    static const uint8_t head[8] = {0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    uint8_t c[4];
    memcpy(out, head, 8);
    color_of(n, c);
    for (int k = 0; k < 4; k++) out[8 + 2 * k] = out[9 + 2 * k] = c[k];
}

// A level's model: the color of each block; and its bytes.
struct image { int w, h, across, down, colors[128]; };
static struct image image_of(int w, int h, int first) {
    struct image m = {w, h, blocks_of(w, bw), blocks_of(h, bh), {0}};
    EXPECT(m.across * m.down <= 128);
    for (int k = 0; k < m.across * m.down; k++) m.colors[k] = first + k;
    return m;
}
static const uint8_t *bytes_of(const struct image *m, GLsizei *size) {
    static uint8_t bytes[128 * 16];
    for (int k = 0; k < m->across * m->down; k++) block_of(m->colors[k], bytes + 16 * k);
    *size = 16 * m->across * m->down;
    return bytes;
}
// The blocks of `from` put into `m` at block (x, y).
static void put(struct image *m, const struct image *from, int x, int y) {
    for (int j = 0; j < from->down; j++)
        for (int i = 0; i < from->across; i++) m->colors[(y + j) * m->across + x + i] = from->colors[j * from->across + i];
}

static GLuint program_of(const char *fs_text) {
    static const char *vs_text = "#version 310 es\nlayout(location = 0) in vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0); }\n";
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
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}
static const char *fetch_2d = "#version 310 es\nprecision highp float;\nlayout(binding = 0) uniform highp sampler2D t;\nuniform int level;\n"
    "out vec4 color;\nvoid main() { color = texelFetch(t, ivec2(gl_FragCoord.xy), level); }\n";
static const char *fetch_array = "#version 310 es\nprecision highp float;\nlayout(binding = 0) uniform highp sampler2DArray t;\nuniform int level;\n"
    "out vec4 color;\nvoid main() { color = texelFetch(t, ivec3(ivec2(gl_FragCoord.xy), level), 0); }\n";

static double linear(int byte) { double v = byte / 255.0; return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); }

// Level (or layer) `level` of the texture bound, drawn and every texel checked against `m`.
static void check(GLuint program, int level, const struct image *m, int line) {
    static uint8_t got[W * H * 4];
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "level"), level);
    glViewport(0, 0, m->w, m->h);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glReadPixels(0, 0, m->w, m->h, GL_RGBA, GL_UNSIGNED_BYTE, got);
    NO_ERROR();
    for (int y = 0; y < m->h; y++)
        for (int x = 0; x < m->w; x++) {
            uint8_t c[4];
            color_of(m->colors[y / bh * m->across + x / bw], c);
            for (int k = 0; k < 4; k++) {
                const int want = srgb && k < 3 ? (int)floor(linear(c[k]) * 255 + 0.5) : c[k], g = got[4 * (y * m->w + x) + k];
                if (abs(g - want) > 1) {
                    fprintf(stderr, "line %d: ASTC %dx%d%s level %d texel (%d, %d) component %d: %d, expected %d\n", line, bw, bh, srgb ? " sRGB" : "", level, x, y, k, g, want);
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

static int lists(const char *name) {
    GLint count = 0;
    int seen = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (int k = 0; k < count; k++) seen += !strcmp((const char *)glGetStringi(GL_EXTENSIONS, (GLuint)k), name);
    return seen == 1 && (desktop || strstr((const char *)glGetString(GL_EXTENSIONS), name) != NULL);
}

static void run(EGLDisplay display) {
    EXPECT(eglBindAPI(desktop ? EGL_OPENGL_API : EGL_OPENGL_ES_API));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR | EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint surface_size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surface_size);
    EXPECT(surface != EGL_NO_SURFACE);
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, desktop ? 4 : 3, EGL_CONTEXT_MINOR_VERSION, desktop ? 6 : 1, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    const PFNGLCOPYIMAGESUBDATAEXTPROC copy = (PFNGLCOPYIMAGESUBDATAEXTPROC)eglGetProcAddress(desktop ? "glCopyImageSubData" : "glCopyImageSubDataEXT");
    EXPECT(copy != NULL);
    static const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint vertex_array = 0, buffer = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    const GLuint p_2d = program_of(fetch_2d), p_array = program_of(fetch_array);

    EXPECT(lists("GL_KHR_texture_compression_astc_ldr"));
    GLint count = 0, listed[64];
    glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &count);
    EXPECT(count == (desktop ? 21 : 39));      // ETC1, ES 3.0's ten, ASTC's 28; core's own and S3TC's three, which leave ASTC's out
    glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, listed);

    for (int f = 0; f < 28; f++) {
        srgb = f / 14, bw = sizes[f % 14][0], bh = sizes[f % 14][1];
        format = (GLenum)((srgb ? GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR : GL_COMPRESSED_RGBA_ASTC_4x4_KHR) + f % 14);
        int seen = 0;
        for (int k = 0; k < count; k++) seen += (GLenum)listed[k] == format;
        EXPECT(seen == !desktop);

        // Two levels.
        GLsizei size = 0;
        const uint8_t *bytes;
        struct image base = image_of(W, H, 1), mip = image_of(W / 2, H / 2, 130);
        const GLuint t = texture_of(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1);
        bytes = bytes_of(&base, &size);
        glCompressedTexImage2D(GL_TEXTURE_2D, 0, format, W, H, 0, size, bytes);
        glCompressedTexImage2D(GL_TEXTURE_2D, 0, format, W, H, 0, size - 16, bytes);
        FAILS(GL_INVALID_VALUE);
        bytes = bytes_of(&mip, &size);
        glCompressedTexImage2D(GL_TEXTURE_2D, 1, format, W / 2, H / 2, 0, size, bytes);
        // A box replaced before the levels have an image: the second row and column on, to the edges.
        struct image box = image_of(W - bw, H - bh, 60);
        bytes = bytes_of(&box, &size);
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, bw, bh, W - bw, H - bh, format, size, bytes);
        NO_ERROR();
        put(&base, &box, 1, 1);
        check(p_2d, 0, &base, __LINE__);
        check(p_2d, 1, &mip, __LINE__);
        // One block, then the last column's lower blocks, now in the image.
        struct image one = image_of(bw, bh, 200), column = image_of(W - (base.across - 1) * bw, 2 * bh, 210);
        bytes = bytes_of(&one, &size);
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 2 * bw, bh, bw, bh, format, size, bytes);
        put(&base, &one, 2, 1);
        bytes = bytes_of(&column, &size);
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, (base.across - 1) * bw, 0, column.w, column.h, format, size, bytes);
        put(&base, &column, base.across - 1, 0);
        NO_ERROR();
        check(p_2d, 0, &base, __LINE__);
        GLint answer = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED, &answer);
        EXPECT(answer == 1);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &answer);
        EXPECT((GLenum)answer == format);
        // Boxes off the blocks: starting inside one, ending inside one, and 4 texels in where blocks are wider.
        bytes = bytes_of(&one, &size);
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 1, 0, bw, bh, format, size, bytes);
        FAILS(GL_INVALID_OPERATION);
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, bh - 1, bw, bh, format, size, bytes);
        FAILS(GL_INVALID_OPERATION);
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, bw - 1, bh, format, size, bytes);
        FAILS(GL_INVALID_OPERATION);
        if (bw > 4) { glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 4, 0, bw, bh, format, size, bytes); FAILS(GL_INVALID_OPERATION); }
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, bw, bh, format, size + 1, bytes);
        FAILS(GL_INVALID_VALUE);
        glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, bw, bh, GL_COMPRESSED_RGBA8_ETC2_EAC, size, bytes);
        FAILS(GL_INVALID_OPERATION);

        // Copies into immutable storage: all of level 0; the last block (partial at both edges) to the first; the first to the last.
        const GLuint u = texture_of(GL_TEXTURE_2D);
        glTexStorage2D(GL_TEXTURE_2D, 1, format, W, H);
        copy(t, GL_TEXTURE_2D, 0, 0, 0, 0, u, GL_TEXTURE_2D, 0, 0, 0, 0, W, H, 1);
        NO_ERROR();
        struct image copied = base;
        check(p_2d, 0, &copied, __LINE__);
        const int right = (base.across - 1) * bw, top = (base.down - 1) * bh;
        copy(t, GL_TEXTURE_2D, 0, 0, bh, 0, u, GL_TEXTURE_2D, 0, bw, 0, 0, bw, bh, 1);
        copied.colors[1] = base.colors[base.across];
        copy(t, GL_TEXTURE_2D, 0, bw, 0, 0, u, GL_TEXTURE_2D, 0, right, top, 0, bw, bh, 1);
        copied.colors[base.across * base.down - 1] = base.colors[1];
        NO_ERROR();
        check(p_2d, 0, &copied, __LINE__);
        copy(t, GL_TEXTURE_2D, 0, 1, 0, 0, u, GL_TEXTURE_2D, 0, 0, 0, 0, bw, bh, 1);
        FAILS(GL_INVALID_VALUE);
        // Texels of 128 bits into blocks, and blocks of an ETC2 image not.
        const GLuint words = texture_of(GL_TEXTURE_2D);
        struct image raw = image_of(3 * bw, 2 * bh, 30);
        bytes = bytes_of(&raw, &size);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, 3, 2, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, bytes);
        copy(words, GL_TEXTURE_2D, 0, 0, 0, 0, u, GL_TEXTURE_2D, 0, 0, bh, 0, 3, 2, 1);
        NO_ERROR();
        put(&copied, &raw, 0, 1);
        glBindTexture(GL_TEXTURE_2D, u);
        check(p_2d, 0, &copied, __LINE__);
        const GLuint etc2 = texture_of(GL_TEXTURE_2D);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_COMPRESSED_RGBA8_ETC2_EAC, W, H);
        copy(etc2, GL_TEXTURE_2D, 0, 0, 0, 0, u, GL_TEXTURE_2D, 0, 0, 0, 0, 4, 4, 1);
        FAILS(GL_INVALID_OPERATION);

        // A 2D array: both layers defined, layer 1's first blocks then replaced by layer 0's.
        const GLuint a = texture_of(GL_TEXTURE_2D_ARRAY);
        struct image layers[2] = {image_of(W, H, 5), image_of(W, H, 77)};
        static uint8_t both[2 * 128 * 16];
        for (int k = 0; k < 2; k++) { bytes = bytes_of(&layers[k], &size); memcpy(both + k * size, bytes, (size_t)size); }
        glCompressedTexImage3D(GL_TEXTURE_2D_ARRAY, 0, format, W, H, 2, 0, 2 * size, both);
        NO_ERROR();
        for (int k = 0; k < 2; k++) check(p_array, k, &layers[k], __LINE__);
        bytes = bytes_of(&one, &size);
        glCompressedTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, bw, 0, 1, bw, bh, 1, format, size, bytes);
        NO_ERROR();
        put(&layers[1], &one, 1, 0);
        for (int k = 0; k < 2; k++) check(p_array, k, &layers[k], __LINE__);

        // Not in 3D textures; never rendered to.
        const GLuint volume = texture_of(GL_TEXTURE_3D);
        glCompressedTexImage3D(GL_TEXTURE_3D, 0, format, bw, bh, 1, 0, 16, bytes);
        FAILS(GL_INVALID_OPERATION);
        GLuint fb = 0;
        glGenFramebuffers(1, &fb);
        glBindFramebuffer(GL_FRAMEBUFFER, fb);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, u, 0);
        EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &fb);
        const GLuint names[] = {t, u, words, etc2, a, volume};
        glDeleteTextures(6, names);
        NO_ERROR();
    }

    if (desktop) {
        // What desktop GL has and ASTC does not: compression from texels, rectangles and 1D arrays, texels read back. A level's
        // blocks read back as they were given.
        const GLenum astc = GL_COMPRESSED_RGBA_ASTC_4x4_KHR;
        const uint32_t texel[4] = {0};
        texture_of(GL_TEXTURE_2D);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)astc, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texel);
        EXPECT(glGetError() != GL_NO_ERROR);
        bw = bh = 4;
        struct image one = image_of(8, 8, 9);
        GLsizei size = 0;
        const uint8_t *bytes = bytes_of(&one, &size);
        glCompressedTexImage2D(GL_TEXTURE_2D, 0, astc, 8, 8, 0, size, bytes);
        NO_ERROR();
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, texel);
        FAILS(GL_INVALID_OPERATION);
        void (*blocks)(GLenum, GLint, void *) = (void (*)(GLenum, GLint, void *))eglGetProcAddress("glGetCompressedTexImage");
        uint8_t back[64] = {0};
        EXPECT(blocks && size == 64);
        blocks(GL_TEXTURE_2D, 0, back);
        NO_ERROR();
        EXPECT(!memcmp(back, bytes, 64));
        const GLenum flat[] = {0x84F5 /* GL_TEXTURE_RECTANGLE */, 0x8C18 /* GL_TEXTURE_1D_ARRAY */};
        for (int k = 0; k < 2; k++) {
            GLuint t = 0;
            glGenTextures(1, &t);
            glBindTexture(flat[k], t);
            glTexStorage2D(flat[k], 1, astc, 8, 8);
            FAILS(GL_INVALID_OPERATION);
        }
    }

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, context) && eglDestroySurface(display, surface));
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    for (desktop = 0; desktop < 2; desktop++) run(display);
    EXPECT(eglTerminate(display));
    puts("gl_texture_astc: ok");
    return 0;
}
