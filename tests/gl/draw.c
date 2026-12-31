// Tezhip's GL ES 2.0 draws: glDrawArrays and glDrawElements from buffer arrays
// into a pbuffer and a framebuffer object, every pixel checked against coverage computed here (pixel
// centers inside a shape; no shape's edge passes through one): GL's rows (the bottom first), uniforms,
// a disabled attribute's current value, interleaved arrays, triangles, strips and fans (rewritten), 8- and
// 16-bit indices from buffers and client memory, a strip's 0xFFFF (a vertex, not a restart), points, the
// depth test, culling with GL's front faces, the scissor, the viewport, the color mask, a matrix attribute's
// columns, gl_DepthRange, gl_PointSize clamped to the reported range, and errors (a draw drawing nothing to an incomplete
// framebuffer object among them), more draws in one frame than one submission carries, and glBufferSubData in place
// past a buffer's written bytes.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define W 8
#define H 8

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

static uint32_t expected[W * H];

static void fill(uint32_t color) { for (int i = 0; i < W * H; i++) expected[i] = color; }

// Pixels whose centers lie in the NDC rectangle [x0, x1) x [y0, y1) (GL's rows: y up) take `color`.
static void rect(float x0, float y0, float x1, float y1, uint32_t color) {
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) {
            float x = (i + 0.5f) / W * 2 - 1, y = (j + 0.5f) / H * 2 - 1;
            if (x >= x0 && x < x1 && y >= y0 && y < y1) expected[j * W + i] = color;
        }
}

#define check(...) check_at(__LINE__)
static void check_at(int line) {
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

static void clear(void) {
    glClearColor(0, 0, 0, 1);
    glClearDepthf(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    fill(rgba(0, 0, 0, 255));
}

static GLuint program_of(const char *vs_text, const char *fs_text) {
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &vs_text, NULL);
    glShaderSource(fs, 1, &fs_text, NULL);
    glCompileShader(vs);
    glCompileShader(fs);
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "position");
    glBindAttribLocation(program, 1, "color");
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

static const char *vertex_text =
    "attribute vec3 position;\n"
    "attribute vec4 color;\n"
    "uniform vec2 offset;\n"
    "varying vec4 v_color;\n"
    "void main() {\n"
    "    v_color = color;\n"
    "    gl_Position = vec4(position.xy + offset, position.z, 1.0);\n"
    "    gl_PointSize = 1.0;\n"
    "}\n";
static const char *fragment_text =
    "precision mediump float;\n"
    "uniform vec4 tint;\n"
    "varying vec4 v_color;\n"
    "void main() { gl_FragColor = v_color * tint; }\n";

// A rectangle's corners as a strip (lower left, lower right, upper left, upper right) at depth z.
static void quad(float *out, float x0, float y0, float x1, float y1, float z) {
    const float v[12] = {x0, y0, z, x1, y0, z, x0, y1, z, x1, y1, z};
    memcpy(out, v, sizeof v);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint deep[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 16, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, deep, &config, 1, &count) && count == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));

    GLuint program = program_of(vertex_text, fragment_text);
    glUseProgram(program);
    GLint tint = glGetUniformLocation(program, "tint");
    GLint offset = glGetUniformLocation(program, "offset");
    glUniform4f(tint, 1, 1, 1, 1);

    // Positions in a buffer, the color a disabled attribute's current value.
    GLuint buffers[3];
    glGenBuffers(3, buffers);
    float corners[12];
    quad(corners, -1, -1, 0, 1, 0);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glVertexAttrib4f(1, 1, 0, 0, 1);

    // A strip over the left half; rows counted from the bottom (the bottom half then).
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    rect(-1, -1, 0, 1, rgba(255, 0, 0, 255));
    check();
    clear();
    glUniform2f(offset, 1, -1);                      // moved right and down: the lower right quarter
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    rect(0, -1, 1, 0, rgba(255, 0, 0, 255));
    check();
    glUniform2f(offset, 0, 0);

    // The uniform block and the current value per draw: two draws, two colors.
    clear();
    glUniform4f(tint, 0.6f, 1, 1, 1);
    glVertexAttrib4f(1, 1, 1, 0, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glUniform4f(tint, 1, 1, 1, 1);
    glUniform2f(offset, 1, 0);
    glVertexAttrib4f(1, 0, 0, 1, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glUniform2f(offset, 0, 0);
    rect(-1, -1, 0, 1, rgba(153, 255, 0, 255));
    rect(0, -1, 1, 1, rgba(0, 0, 255, 255));
    check();

    // Interleaved position and color, normalized bytes: a fan, and triangles from 16-bit buffer indices.
    struct { float p[3]; uint8_t c[4]; } fan[4] = {
        {{-1, 0, 0}, {0, 255, 0, 255}}, {{1, 0, 0}, {0, 255, 0, 255}}, {{1, 1, 0}, {0, 255, 0, 255}}, {{-1, 1, 0}, {0, 255, 0, 255}},
    };
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof fan, fan, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof fan[0], NULL);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof fan[0], (const void *)(uintptr_t)12);
    glEnableVertexAttribArray(1);
    clear();
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    rect(-1, 0, 1, 1, rgba(0, 255, 0, 255));
    check();
    const uint16_t list[6] = {0, 1, 2, 0, 2, 3};
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[2]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof list, list, GL_STATIC_DRAW);
    clear();
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL);
    rect(-1, 0, 1, 1, rgba(0, 255, 0, 255));
    check();
    // The second triangle alone, from byte offset 6.
    clear();
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, (const void *)(uintptr_t)6);
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) {
            float x = (i + 0.5f) / W * 2 - 1, y = (j + 0.5f) / H * 2 - 1;
            if (y >= 0 && y < 1 && x >= -1 && x < 1 && y > (x + 1) / 2) expected[j * W + i] = rgba(0, 255, 0, 255);
        }
    check();
    // 8-bit indices from client memory, as a fan.
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    const uint8_t bytes[4] = {0, 1, 2, 3};
    clear();
    glDrawElements(GL_TRIANGLE_FAN, 4, GL_UNSIGNED_BYTE, bytes);
    rect(-1, 0, 1, 1, rgba(0, 255, 0, 255));
    check();
    glDisableVertexAttribArray(1);

    // An indexed fan of 100,000 triangles, whose indices as a list take more than a transient ring slice (1 MiB); all
    // but the last two have no area.
    enum { FAN = 100002 };
    uint16_t *around = malloc(FAN * sizeof *around);
    for (int k = 0; k < FAN; k++) around[k] = k == 0 ? 0 : k < FAN - 2 ? 1 : k - FAN + 4;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[2]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, FAN * sizeof *around, around, GL_STATIC_DRAW);
    free(around);
    glVertexAttrib4f(1, 0, 1, 0, 1);
    clear();
    glDrawElements(GL_TRIANGLE_FAN, FAN, GL_UNSIGNED_SHORT, NULL);
    rect(-1, 0, 1, 1, rgba(0, 255, 0, 255));
    check();

    // A strip whose index is 0xFFFF: vertex 65535, not a restart (ES 2.0 has none).
    float *many = calloc(65536, 3 * sizeof(float));
    quad(many, -1, -1, 1, 0, 0);
    memcpy(many + 3 * 65535, many + 9, 3 * sizeof(float));
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, 65536 * 3 * sizeof(float), many, GL_STATIC_DRAW);
    free(many);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, NULL);
    const uint16_t strip[4] = {0, 1, 2, 0xffff};
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[2]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof strip, strip, GL_STATIC_DRAW);
    glVertexAttrib4f(1, 1, 1, 1, 1);
    clear();
    glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, NULL);
    rect(-1, -1, 1, 0, rgba(255, 255, 255, 255));
    check();

    // Points: one pixel each, at pixel centers.
    const float dots[6] = {(2 + 0.5f) / W * 2 - 1, (5 + 0.5f) / H * 2 - 1, 0, (6 + 0.5f) / W * 2 - 1, (1 + 0.5f) / H * 2 - 1, 0};
    glBufferData(GL_ARRAY_BUFFER, sizeof dots, dots, GL_STATIC_DRAW);
    clear();
    glDrawArrays(GL_POINTS, 0, 2);
    expected[5 * W + 2] = rgba(255, 255, 255, 255);
    expected[1 * W + 6] = rgba(255, 255, 255, 255);
    check();

    // Depth: GL's z (-1 near, 1 far) under GL_LESS; a nearer quad wins whatever the order.
    float layers[36];
    quad(layers, -1, -1, 1, 1, 0.5f);
    quad(layers + 12, -1, -1, 0, 1, -0.5f);
    quad(layers + 24, -1, -1, 1, 0, 0.9f);
    glBufferData(GL_ARRAY_BUFFER, sizeof layers, layers, GL_STATIC_DRAW);
    glEnable(GL_DEPTH_TEST);
    clear();
    glVertexAttrib4f(1, 1, 0, 0, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glVertexAttrib4f(1, 0, 1, 0, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 4, 4);
    glVertexAttrib4f(1, 0, 0, 1, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 8, 4);
    rect(-1, -1, 1, 1, rgba(255, 0, 0, 255));
    rect(-1, -1, 0, 1, rgba(0, 255, 0, 255));
    check();
    // With the depth mask off, a nearer quad draws but leaves the depth as it was.
    glDepthMask(GL_FALSE);
    float near[12];
    quad(near, 0, -1, 1, 1, -0.9f);
    glBufferSubData(GL_ARRAY_BUFFER, 24 * sizeof(float), sizeof near, near);
    glVertexAttrib4f(1, 1, 1, 0, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 8, 4);
    glDepthMask(GL_TRUE);
    glVertexAttrib4f(1, 0, 1, 1, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);       // z 0.5: behind nothing at the right half (depth still 0.5's)
    rect(0, -1, 1, 1, rgba(255, 255, 0, 255));
    check();
    glDisable(GL_DEPTH_TEST);

    // Culling: GL's front faces are counter-clockwise; GL_BACK culls the clockwise triangle.
    const float faces[18] = {-1, -1, 0, 0, -1, 0, -1, 1, 0,   /* left: counter-clockwise */
                             0, -1, 0, 0, 1, 0, 1, -1, 0};    /* right: clockwise */
    glBufferData(GL_ARRAY_BUFFER, sizeof faces, faces, GL_STATIC_DRAW);
    glEnable(GL_CULL_FACE);
    clear();
    glVertexAttrib4f(1, 1, 1, 1, 1);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) {
            float x = (i + 0.5f) / W * 2 - 1, y = (j + 0.5f) / H * 2 - 1;
            if (x < 0 && x + 1 + (y + 1) / 2 < 1) expected[j * W + i] = rgba(255, 255, 255, 255);
        }
    check();
    glDisable(GL_CULL_FACE);

    // The scissor and the viewport (GL's rows), and the color mask.
    float whole[12];
    quad(whole, -1, -1, 1, 1, 0);
    glBufferData(GL_ARRAY_BUFFER, sizeof whole, whole, GL_STATIC_DRAW);
    clear();
    glEnable(GL_SCISSOR_TEST);
    glScissor(1, 2, 3, 4);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_SCISSOR_TEST);
    for (int j = 2; j < 6; j++)
        for (int i = 1; i < 4; i++) expected[j * W + i] = rgba(255, 255, 255, 255);
    check();
    clear();
    glViewport(4, 0, 4, 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glViewport(0, 0, W, H);
    for (int j = 0; j < 2; j++)
        for (int i = 4; i < 8; i++) expected[j * W + i] = rgba(255, 255, 255, 255);
    check();
    clear();
    glColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    fill(rgba(0, 255, 0, 255));
    check();

    // Into a framebuffer object's texture, then read back.
    GLuint texture, fb;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    clear();
    glUniform2f(offset, 0, 1);                       // the upper half
    glVertexAttrib4f(1, 0, 1, 1, 1);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glUniform2f(offset, 0, 0);
    rect(-1, 0, 1, 1, rgba(0, 255, 255, 255));
    check();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    fill(rgba(0, 255, 0, 255));
    check();                                         // the pbuffer as the color-mask draw left it

    // A matrix attribute reads a location a column (GL ES 2.0, 2.10.4): mat2 m's columns at m's location and
    // the next, from their current values, then the second from an array.
    GLuint matrix = program_of(
        "attribute vec3 position;\nattribute mat2 m;\nvarying vec4 v_color;\n"
        "void main() { v_color = vec4(m[0], m[1]); gl_Position = vec4(position, 1.0); gl_PointSize = 1.0; }\n",
        "precision mediump float;\nvarying vec4 v_color;\nvoid main() { gl_FragColor = v_color; }\n");
    glUseProgram(matrix);
    GLint m = glGetAttribLocation(matrix, "m");
    EXPECT(m >= 1 && m + 1 < 16);
    GLuint matrix_buffers[2];
    glGenBuffers(2, matrix_buffers);
    float full[12];
    quad(full, -1, -1, 1, 1, 0);
    glBindBuffer(GL_ARRAY_BUFFER, matrix_buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof full, full, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glDisableVertexAttribArray(m);
    glDisableVertexAttribArray(m + 1);
    glVertexAttrib2f(m, 0.2f, 0.4f);
    glVertexAttrib2f(m + 1, 0.6f, 0.8f);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    fill(rgba(51, 102, 153, 204));
    check();
    const float second_column[8] = {1, 0, 1, 0, 1, 0, 1, 0};
    glBindBuffer(GL_ARRAY_BUFFER, matrix_buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof second_column, second_column, GL_STATIC_DRAW);
    glVertexAttribPointer(m + 1, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(m + 1);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    fill(rgba(51, 102, 255, 0));
    check();
    glDisableVertexAttribArray(m + 1);

    // gl_DepthRange follows glDepthRangef: near, far and diff as the color, the range changed between draws.
    GLuint ranges = program_of(
        "attribute vec3 position;\nvoid main() { gl_Position = vec4(position, 1.0); gl_PointSize = 1.0; }\n",
        "precision mediump float;\nvoid main() { gl_FragColor = vec4(gl_DepthRange.near, gl_DepthRange.far, gl_DepthRange.diff, 1.0); }\n");
    glUseProgram(ranges);
    glDepthRangef(0.2f, 0.6f);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    fill(rgba(51, 153, 102, 255));
    check();
    glDepthRangef(0.4f, 0.8f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    fill(rgba(102, 204, 102, 255));
    check();
    glDepthRangef(0, 1);

    // gl_PointSize past GL_ALIASED_POINT_SIZE_RANGE's 256 is clamped to it: a point of 1000 at the left edge of
    // a 160-pixel-wide target covers its first 128 columns only.
    GLfloat range[2] = {0, 0};
    glGetFloatv(GL_ALIASED_POINT_SIZE_RANGE, range);
    EXPECT(range[0] == 1 && range[1] == 256);
    GLuint big_point = program_of(
        "attribute vec3 position;\nvoid main() { gl_Position = vec4(position, 1.0); gl_PointSize = 1000.0; }\n",
        "precision mediump float;\nvoid main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }\n");
    glUseProgram(big_point);
    GLuint wide_target, wide_framebuffer;
    glGenTextures(1, &wide_target);
    glBindTexture(GL_TEXTURE_2D, wide_target);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 160, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &wide_framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, wide_framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, wide_target, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, 160, 4);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    const float left_edge[3] = {-1, 0, 0};
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, left_edge);
    glDrawArrays(GL_POINTS, 0, 1);
    static uint32_t wide_pixels[160 * 4];
    glReadPixels(0, 0, 160, 4, GL_RGBA, GL_UNSIGNED_BYTE, wide_pixels);
    EXPECT(glGetError() == GL_NO_ERROR);
    for (int i = 0; i < 160 * 4; i++) {
        uint32_t want = (i % 160) < 128 ? rgba(255, 0, 0, 255) : rgba(0, 0, 0, 255);
        if (wide_pixels[i] != want) { fprintf(stderr, "point clamp: pixel (%d, %d): %08x, expected %08x\n", i % 160, i / 160, wide_pixels[i], want); exit(1); }
    }

    // A draw that draws nothing (no program, or one vertex of a triangle) to an incomplete framebuffer object
    // still reports GL_INVALID_FRAMEBUFFER_OPERATION.
    GLuint empty_framebuffer;
    glGenFramebuffers(1, &empty_framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, empty_framebuffer);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
    glDrawArrays(GL_TRIANGLES, 0, 1);
    EXPECT(glGetError() == GL_INVALID_FRAMEBUFFER_OPERATION);
    glUseProgram(0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    EXPECT(glGetError() == GL_INVALID_FRAMEBUFFER_OPERATION);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &empty_framebuffer);
    glDeleteFramebuffers(1, &wide_framebuffer);
    glDeleteTextures(1, &wide_target);
    glViewport(0, 0, W, H);
    glUseProgram(program);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, NULL);
    fill(rgba(102, 204, 102, 255));                  // the pbuffer as the depth range draw left it

    // Errors; nothing drawn without a program.
    glDrawArrays(0x77, 0, 3);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glDrawArrays(GL_TRIANGLES, 0, -1);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, list);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glUseProgram(0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    EXPECT(glGetError() == GL_NO_ERROR);
    check();

    // More draws than one submission carries (src/gl/usage.yugo: submission_draws, 4,096): 9,600 points added
    // into the pixels in turn, every other one through client indices (ring slices), over three submissions;
    // each pixel counts the 150 it took.
    glUseProgram(program);
    glUniform2f(offset, 0, 0);
    glUniform4f(tint, 1, 1, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    float centers[W * H * 3];
    uint8_t pixel_indices[W * H];
    for (int i = 0; i < W * H; i++) {
        centers[3 * i] = ((i % W) + 0.5f) / W * 2 - 1;
        centers[3 * i + 1] = ((i / W) + 0.5f) / H * 2 - 1;
        centers[3 * i + 2] = 0;
        pixel_indices[i] = (uint8_t)i;
    }
    GLuint points;
    glGenBuffers(1, &points);
    glBindBuffer(GL_ARRAY_BUFFER, points);
    glBufferData(GL_ARRAY_BUFFER, sizeof centers, centers, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glVertexAttrib4f(1, 1.0f / 255, 0, 0, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    clear();
    for (int k = 0; k < 150 * W * H; k++) {
        if (k % 2 != 0) glDrawElements(GL_POINTS, 1, GL_UNSIGNED_BYTE, &pixel_indices[k % (W * H)]);
        else glDrawArrays(GL_POINTS, k % (W * H), 1);
    }
    fill(rgba(150, 0, 0, 255));
    check();
    glDisable(GL_BLEND);

    // A buffer defined without data takes glBufferSubData in place outside the bytes written since (no recorded draw
    // reads them), and through a copy inside them: point 0 written and drawn red, point 1 written past it and drawn
    // green, then slot 0 rewritten with pixel 2's center and drawn blue. Each draw reads its bytes as they were.
    glBufferData(GL_ARRAY_BUFFER, sizeof centers, NULL, GL_STREAM_DRAW);
    clear();
    glBufferSubData(GL_ARRAY_BUFFER, 0, 3 * sizeof(float), &centers[0]);
    glVertexAttrib4f(1, 1, 0, 0, 1);
    glDrawArrays(GL_POINTS, 0, 1);
    glBufferSubData(GL_ARRAY_BUFFER, 3 * sizeof(float), 3 * sizeof(float), &centers[3]);
    glVertexAttrib4f(1, 0, 1, 0, 1);
    glDrawArrays(GL_POINTS, 1, 1);
    glBufferSubData(GL_ARRAY_BUFFER, 0, 3 * sizeof(float), &centers[6]);
    glVertexAttrib4f(1, 0, 0, 1, 1);
    glDrawArrays(GL_POINTS, 0, 1);
    expected[0] = rgba(255, 0, 0, 255);
    expected[1] = rgba(0, 255, 0, 255);
    expected[2] = rgba(0, 0, 255, 255);
    check();
    glDeleteBuffers(1, &points);

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, context) && eglDestroySurface(display, surface) && eglTerminate(display));
    printf("gl draw: ok\n");
    return 0;
}
