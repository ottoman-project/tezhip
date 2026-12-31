// Tezhip's GL ES 2.0 copies, client arrays and alpha-less destinations, every pixel
// checked: glCopyTexImage2D and glCopyTexSubImage2D for every format (a blit for RGBA, RGB and LUMINANCE,
// memory for ALPHA and LUMINANCE_ALPHA), clipped at the framebuffer's edges, from a 565 renderbuffer, and
// their errors; client arrays from glDrawArrays (from a first vertex past 0) and glDrawElements, mixed with
// buffer arrays, and one past 1 MiB; destination alpha reading 1 on an RGB8 target, and alpha read as 1
// from an RGB texture whose stored alpha is not; 0xFFFF written into an index buffer after its scan.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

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
    glBindAttribLocation(program, 1, "color");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}

#define check(expected, w, h) check_at(__LINE__, expected, w, h)
static void check_at(int line, const uint32_t *expected, int w, int h) {
    uint32_t got[64];
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, error); exit(1); }
    for (int i = 0; i < w * h; i++)
        if (got[i] != expected[i]) {
            fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % w, i / w, got[i], expected[i]);
            exit(1);
        }
}

// Four quadrants of the pbuffer, each its color (lower left, lower right, upper left, upper right).
static const uint32_t quadrants[4] = {0xff201008u, 0x80403020u, 0xff806040u, 0x40c0a080u};

static void paint(void) {
    glEnable(GL_SCISSOR_TEST);
    for (int q = 0; q < 4; q++) {
        uint32_t v = quadrants[q];
        glScissor((q % 2) * 2, (q / 2) * 2, 2, 2);
        glClearColor((v & 255) / 255.0f, ((v >> 8) & 255) / 255.0f, ((v >> 16) & 255) / 255.0f, (v >> 24) / 255.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glDisable(GL_SCISSOR_TEST);
}

static uint32_t at(int x, int y) { return quadrants[(y / 2) * 2 + x / 2]; }

// Reads level 0 of `texture` (RGB or RGBA) through a framebuffer: w by h texels.
static void texels_of(GLuint texture, uint32_t *out, int w, int h) {
    GLuint fb;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out);
    EXPECT(glGetError() == GL_NO_ERROR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fb);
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
    uint32_t expected[64], got[64];

    // glCopyTexImage2D of the whole pbuffer, and of a rectangle reaching past its lower left (its texels
    // inside are copied; the others are undefined and not looked at).
    paint();
    GLuint tex[6];
    glGenTextures(6, tex);
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, W, H, 0);
    EXPECT(glGetError() == GL_NO_ERROR);
    texels_of(tex[0], got, W, H);
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) EXPECT(got[j * W + i] == at(i, j));
    glBindTexture(GL_TEXTURE_2D, tex[1]);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, -1, -1, 3, 3, 0);
    texels_of(tex[1], got, 3, 3);
    for (int j = 1; j < 3; j++)
        for (int i = 1; i < 3; i++) EXPECT(got[j * 3 + i] == at(i - 1, j - 1));
    // glCopyTexSubImage2D into the middle of the first; the rest keeps its texels.
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 1, 1, 2, 2, 2, 2);
    texels_of(tex[0], got, W, H);
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) {
            int inside = i >= 1 && i < 3 && j >= 1 && j < 3;
            EXPECT(got[j * W + i] == (inside ? at(i + 1, j + 1) : at(i, j)));
        }
    // RGB: the copy brings alpha along in storage, but the texture reads alpha 1.
    glBindTexture(GL_TEXTURE_2D, tex[2]);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, W, H, 0);
    texels_of(tex[2], got, W, H);
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) EXPECT(got[j * W + i] == (at(i, j) | 0xff000000u));

    // LUMINANCE (a blit's red), ALPHA and LUMINANCE_ALPHA (through memory): read by sampling.
    const char *sample_vs = "attribute vec2 p;\nvarying vec2 uv;\nvoid main() { uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
    const char *sample_fs = "precision mediump float;\nuniform sampler2D tex;\nvarying vec2 uv;\nvoid main() { gl_FragColor = texture2D(tex, uv); }\n";
    GLuint sampler = link(sample_vs, sample_fs);
    glUseProgram(sampler);
    const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint buffers[3];
    glGenBuffers(3, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    const GLenum formats[3] = {GL_LUMINANCE, GL_ALPHA, GL_LUMINANCE_ALPHA};
    for (int f = 0; f < 3; f++) {
        paint();
        glBindTexture(GL_TEXTURE_2D, tex[3 + f]);
        glCopyTexImage2D(GL_TEXTURE_2D, 0, formats[f], 0, 0, W, H, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        EXPECT(glGetError() == GL_NO_ERROR);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        for (int j = 0; j < H; j++)
            for (int i = 0; i < W; i++) {
                uint32_t v = at(i, j);
                unsigned r = v & 255, a = v >> 24;
                expected[j * W + i] = formats[f] == GL_LUMINANCE ? rgba(r, r, r, 255) : formats[f] == GL_ALPHA ? rgba(0, 0, 0, a) : rgba(r, r, r, a);
            }
        check(expected, W, H);
    }
    // ALPHA from a framebuffer without alpha is an error; so is a level never defined.
    GLuint fb, rb;
    glGenFramebuffers(1, &fb);
    glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGB565, W, H);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
    glClearColor(1.0f, 0.6f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindTexture(GL_TEXTURE_2D, tex[3]);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, 0, 0, W, H, 0);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, W, H, 0);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 3, 0, 0, 0, 0, 1, 1);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, W, H, 1);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    // RGB from the 565 renderbuffer: widened as GL rounds (green 0.6 is 38 of 63, which reads 154).
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, W, H, 0);
    EXPECT(glGetError() == GL_NO_ERROR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    texels_of(tex[3], got, W, H);
    for (int i = 0; i < W * H; i++) EXPECT(got[i] == rgba(255, 154, 0, 255));

    // Client arrays: glDrawArrays from vertex 2 of six (positions and colors from client memory).
    const char *color_vs = "attribute vec2 p;\nattribute vec4 color;\nvarying vec4 v;\nvoid main() { v = color; gl_Position = vec4(p, 0.0, 1.0); }\n";
    const char *color_fs = "precision mediump float;\nvarying vec4 v;\nvoid main() { gl_FragColor = v; }\n";
    GLuint colored = link(color_vs, color_fs);
    glUseProgram(colored);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    const float six[12] = {9, 9, 9, 9, -1, -1, 1, -1, -1, 1, 1, 1};
    const uint8_t colors[24] = {0, 0, 0, 0, 0, 0, 0, 0, 10, 20, 30, 255, 10, 20, 30, 255, 10, 20, 30, 255, 10, 20, 30, 255};
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, six);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, colors);
    glEnableVertexAttribArray(1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 2, 4);
    for (int i = 0; i < W * H; i++) expected[i] = rgba(10, 20, 30, 255);
    check(expected, W, H);
    // glDrawElements from client indices 2..5 into the same arrays, then with positions from a buffer and colors
    // from client memory (both rebased to vertex 2).
    const uint16_t client_indices[4] = {2, 3, 4, 5};
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, client_indices);
    check(expected, W, H);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof six, six, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    const uint8_t other[24] = {0, 0, 0, 0, 0, 0, 0, 0, 90, 80, 70, 255, 90, 80, 70, 255, 90, 80, 70, 255, 90, 80, 70, 255};
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, other);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, client_indices);
    for (int i = 0; i < W * H; i++) expected[i] = rgba(90, 80, 70, 255);
    check(expected, W, H);
    // A client array past 1 MiB (its own buffer): the quad at its last four vertices.
    const int many = 70000;
    float *big = calloc((size_t)many, 4 * sizeof(float));
    const float quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    for (int k = 0; k < 4; k++) { big[4 * (many - 4 + k)] = quad[2 * k]; big[4 * (many - 4 + k) + 1] = quad[2 * k + 1]; }
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, big);
    glDisableVertexAttribArray(1);
    glVertexAttrib4f(1, 0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, many);       // every triangle green, the last two the quad
    for (int i = 0; i < W * H; i++) expected[i] = rgba(0, 255, 0, 255);
    check(expected, W, H);
    free(big);

    // An RGB8 target: destination alpha reads 1 (DST_ALPHA is ONE, ONE_MINUS_DST_ALPHA ZERO).
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGB8_OES, W, H);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearColor(0.25f, 0.25f, 0.25f, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA);
    glVertexAttrib4f(1, 1, 0, 1, 0.5f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_BLEND);
    for (int i = 0; i < W * H; i++) expected[i] = rgba(255, 0, 255, 255);
    check(expected, W, H);
    // An RGB texture whose stored alpha is the copy's (0x80, 0x40 in places): blending still reads 1.
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[2], 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_BLEND);
    check(expected, W, H);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // 0xFFFF written into an index buffer whose scan found none: the strip draws through vertex 65535.
    float *positions = calloc(65536, 2 * sizeof(float));
    positions[0] = -1; positions[1] = -1; positions[2] = 1; positions[3] = -1; positions[4] = -1; positions[5] = 1;
    positions[2 * 65535] = 1; positions[2 * 65535 + 1] = 1;
    positions[2 * 3] = 1; positions[2 * 3 + 1] = 1;
    glBufferData(GL_ARRAY_BUFFER, 65536 * 2 * sizeof(float), positions, GL_STATIC_DRAW);
    free(positions);
    const uint16_t strip[4] = {0, 1, 2, 3};
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[2]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof strip, strip, GL_STATIC_DRAW);
    glVertexAttrib4f(1, 1, 1, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, NULL);
    for (int i = 0; i < W * H; i++) expected[i] = rgba(255, 255, 255, 255);
    check(expected, W, H);
    const uint16_t last = 0xffff;
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 6, 2, &last);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, NULL);
    check(expected, W, H);

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, context) && eglDestroySurface(display, surface) && eglTerminate(display));
    printf("gl copies: ok\n");
    return 0;
}
