// Tezhip's GL ES 2.0 fixed-function state, every pixel checked with values exact
// in 8 bits: blend factors, separate alpha, the constant color and every equation (min and max from
// GL_EXT_blend_minmax); depth functions; stencil functions, operations, value and write masks, and
// separate faces; cull modes and front faces; polygon offset; partly masked color and stencil clears;
// queries and errors.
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
static float u(unsigned v) { return v / 255.0f; }

static GLint color_location;

// Draws the NDC rectangle [x0, x1) x [y0, y1) at depth z in color (r, g, b, a), counter-clockwise (front)
// or clockwise (`clockwise`).
static void draw_rect(float x0, float y0, float x1, float y1, float z, float r, float g, float b, float a, int clockwise) {
    const float ccw[18] = {x0, y0, z, x1, y0, z, x0, y1, z, x1, y0, z, x1, y1, z, x0, y1, z};
    const float cw[18] = {x0, y0, z, x0, y1, z, x1, y0, z, x1, y0, z, x0, y1, z, x1, y1, z};
    glBufferData(GL_ARRAY_BUFFER, sizeof ccw, clockwise ? cw : ccw, GL_STREAM_DRAW);
    glUniform4f(color_location, r, g, b, a);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

static void full(float z, float r, float g, float b, float a) { draw_rect(-1, -1, 1, 1, z, r, g, b, a, 0); }

#define expect_all(color) expect_region_at(__LINE__, -1, -1, 1, 1, color, 0)
#define expect_region(x0, y0, x1, y1, inside, outside) expect_region_at(__LINE__, x0, y0, x1, y1, inside, outside)
static void expect_region_at(int line, float x0, float y0, float x1, float y1, uint32_t inside, uint32_t outside) {
    uint32_t got[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, error); exit(1); }
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) {
            float x = (i + 0.5f) / W * 2 - 1, y = (j + 0.5f) / H * 2 - 1;
            uint32_t want = x >= x0 && x < x1 && y >= y0 && y < y1 ? inside : outside;
            if (got[j * W + i] != want) {
                fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i, j, got[j * W + i], want);
                exit(1);
            }
        }
}

static void clear_to(float r, float g, float b, float a) {
    glClearColor(r, g, b, a);
    glClearDepthf(1);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint deep[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 16, EGL_STENCIL_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, deep, &config, 1, &count) && count == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    EXPECT(strstr((const char *)glGetString(GL_EXTENSIONS), "GL_EXT_blend_minmax") != NULL);

    const char *vs_text = "attribute vec3 p;\nvoid main() { gl_Position = vec4(p, 1.0); }\n";
    const char *fs_text = "precision mediump float;\nuniform vec4 color;\nvoid main() { gl_FragColor = color; }\n";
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
    glUseProgram(program);
    color_location = glGetUniformLocation(program, "color");
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);

    // Blending: ONE, ONE adds.
    clear_to(u(0x40), 0, u(0x10), 1);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    full(0, u(0x80), u(0x80), 0, 0);
    expect_all(rgba(0xc0, 0x80, 0x10, 0xff));
    // SRC_ALPHA, ONE_MINUS_SRC_ALPHA: red at 0x80 alpha over blue.
    clear_to(0, 0, 1, 1);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    full(0, 1, 0, 0, u(0x80));
    // Alpha blends with the same factors: (0x80/255)^2 + 1 * 0x7f/255 = 0.7500, 191.25 -> 0xbf.
    expect_all(rgba(0x80, 0, 0x7f, 0xbf));
    // Separate alpha: color by SRC_ALPHA, alpha kept (ZERO, ONE).
    clear_to(0, 0, 0, u(0x30));
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ZERO, GL_ZERO, GL_ONE);
    full(0, 1, 1, 1, u(0x80));
    expect_all(rgba(0x80, 0x80, 0x80, 0x30));
    // The constant color.
    clear_to(0, 0, 0, 1);
    glBlendFunc(GL_CONSTANT_COLOR, GL_ZERO);
    glBlendColor(u(0x40), u(0x80), u(0xc0), 1);
    full(0, 1, 1, 1, 1);
    expect_all(rgba(0x40, 0x80, 0xc0, 0xff));
    glBlendColor(u(0x20), 0, 0, u(0x60));
    glBlendFunc(GL_CONSTANT_ALPHA, GL_ZERO);
    full(0, 1, 1, 1, 1);
    expect_all(rgba(0x60, 0x60, 0x60, 0x60));
    // Equations: subtract, reverse subtract (clamped at 0), min and max.
    glBlendFunc(GL_ONE, GL_ONE);
    clear_to(u(0x40), u(0x40), u(0x40), 1);
    glBlendEquation(GL_FUNC_SUBTRACT);
    full(0, u(0xc0), u(0x20), u(0x40), 1);
    expect_all(rgba(0x80, 0, 0, 0));
    clear_to(u(0x40), u(0x40), u(0x40), 1);
    glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
    full(0, u(0x10), u(0x60), u(0x40), 0);
    expect_all(rgba(0x30, 0, 0, 0xff));
    clear_to(u(0x40), u(0x40), u(0x40), u(0x40));
    glBlendEquationSeparate(GL_MIN_EXT, GL_MAX_EXT);
    full(0, u(0x10), u(0x80), u(0x40), u(0x80));
    expect_all(rgba(0x10, 0x40, 0x40, 0x80));
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ZERO);
    glDisable(GL_BLEND);

    // Depth functions: GREATER, then EQUAL against what it left.
    glEnable(GL_DEPTH_TEST);
    glClearDepthf(0.5f);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDepthFunc(GL_GREATER);
    draw_rect(-1, -1, 0, 1, 0.5f, 1, 0, 0, 1, 0);     // depth 0.75 > 0.5: drawn
    draw_rect(0, -1, 1, 1, -0.5f, 0, 1, 0, 1, 0);     // depth 0.25: not
    expect_region(-1, -1, 0, 1, rgba(0xff, 0, 0, 0xff), rgba(0, 0, 0, 0xff));
    glDepthFunc(GL_EQUAL);
    full(0.5f, 0, 0, 1, 1);                           // equal where the red quad wrote 0.75
    expect_region(-1, -1, 0, 1, rgba(0, 0, 0xff, 0xff), rgba(0, 0, 0, 0xff));
    // Polygon offset: the same quad again fails LESS, and passes it pulled nearer.
    glDepthFunc(GL_LESS);
    glClearDepthf(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    full(0, 1, 0, 0, 1);
    full(0, 0, 1, 0, 1);
    expect_all(rgba(0xff, 0, 0, 0xff));
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(0, -8);
    full(0, 0, 1, 0, 1);
    glDisable(GL_POLYGON_OFFSET_FILL);
    expect_all(rgba(0, 0xff, 0, 0xff));
    glDisable(GL_DEPTH_TEST);

    // Stencil: mark the left half (REPLACE 1, color masked), then draw where it is 1.
    clear_to(0, 0, 0, 1);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 1, 0xff);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    draw_rect(-1, -1, 0, 1, 0, 1, 1, 1, 1, 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilFunc(GL_EQUAL, 1, 0xff);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    full(0, 1, 1, 0, 1);
    expect_region(-1, -1, 0, 1, rgba(0xff, 0xff, 0, 0xff), rgba(0, 0, 0, 0xff));
    // INCR twice on the lower half (2 there, left; 1 on the right half's bottom: it was 0), then EQUAL 2.
    glStencilFunc(GL_ALWAYS, 0, 0xff);
    glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    draw_rect(-1, -1, 1, 0, 0, 1, 1, 1, 1, 0);
    draw_rect(-1, -1, 0, 0, 0, 1, 1, 1, 1, 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glStencilFunc(GL_EQUAL, 3, 0xff);                 // left bottom: 1 + 2
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    full(0, 0, 1, 1, 1);
    expect_region(-1, -1, 0, 0, rgba(0, 0xff, 0xff, 0xff), rgba(0, 0, 0, 0xff));
    // The value mask: EQUAL 1 under mask 1 passes where the stencil is odd (1 and 3).
    glClear(GL_COLOR_BUFFER_BIT);
    glStencilFunc(GL_EQUAL, 1, 1);
    full(0, 1, 0, 1, 1);
    for (;;) {
        uint32_t got[W * H];
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
        // Stencil now: left top 1, left bottom 3, right bottom 1, right top 0.
        for (int j = 0; j < H; j++)
            for (int i = 0; i < W; i++) {
                int odd = i < W / 2 || j < H / 2;
                EXPECT(got[j * W + i] == (odd ? rgba(0xff, 0, 0xff, 0xff) : rgba(0, 0, 0, 0xff)));
            }
        break;
    }
    // References changing within one pass, the pipeline the same: each draw takes its own.
    glStencilFunc(GL_EQUAL, 3, 0xff);
    full(0, 1, 0, 0, 1);
    glStencilFunc(GL_EQUAL, 0, 0xff);
    full(0, 0, 1, 0, 1);
    for (;;) {
        uint32_t got[W * H];
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
        for (int j = 0; j < H; j++)
            for (int i = 0; i < W; i++) {
                uint32_t want = (i < W / 2 && j < H / 2) ? rgba(0xff, 0, 0, 0xff) : (i >= W / 2 && j >= H / 2) ? rgba(0, 0xff, 0, 0xff)
                    : rgba(0xff, 0, 0xff, 0xff);
                EXPECT(got[j * W + i] == want);
            }
        break;
    }
    // Separate faces: front faces pass where 1, back faces where 0.
    glClear(GL_COLOR_BUFFER_BIT);
    glStencilFuncSeparate(GL_FRONT, GL_EQUAL, 3, 0xff);
    glStencilFuncSeparate(GL_BACK, GL_EQUAL, 0, 0xff);
    draw_rect(-1, -1, 1, 1, 0, 1, 0, 0, 1, 0);        // front: left bottom only
    draw_rect(-1, -1, 1, 1, 0, 0, 1, 0, 1, 1);        // back: right top only
    for (;;) {
        uint32_t got[W * H];
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
        for (int j = 0; j < H; j++)
            for (int i = 0; i < W; i++) {
                uint32_t want = (i < W / 2 && j < H / 2) ? rgba(0xff, 0, 0, 0xff) : (i >= W / 2 && j >= H / 2) ? rgba(0, 0xff, 0, 0xff) : rgba(0, 0, 0, 0xff);
                EXPECT(got[j * W + i] == want);
            }
        break;
    }
    // A stencil clear through write mask 0x0c: the right top's 0 becomes 0x0c, the left bottom's 3 0x0f.
    glStencilMask(0x0c);
    glClearStencil(0xff);
    glClear(GL_STENCIL_BUFFER_BIT);
    glStencilMask(0xff);
    glClear(GL_COLOR_BUFFER_BIT);
    glStencilFunc(GL_EQUAL, 0x0f, 0xff);
    full(0, 1, 1, 1, 1);
    expect_region(-1, -1, 0, 0, rgba(0xff, 0xff, 0xff, 0xff), rgba(0, 0, 0, 0xff));
    glClear(GL_COLOR_BUFFER_BIT);
    glStencilFunc(GL_EQUAL, 0x0c, 0xff);
    full(0, 0, 0, 1, 1);
    expect_region(0, 0, 1, 1, rgba(0, 0, 0xff, 0xff), rgba(0, 0, 0, 0xff));
    // The clear value is masked to the stencil's 8 bits, not clamped (GL ES 2.0, 4.2.3): 0x1f3 is 0xf3, which
    // through write mask 0x0c writes 0 (clamped to 0xff, it would write 0x0c), and unmasked clears to 0xf3.
    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    glStencilMask(0x0c);
    glClearStencil(0x1f3);
    glClear(GL_STENCIL_BUFFER_BIT);
    glStencilMask(0xff);
    glClear(GL_COLOR_BUFFER_BIT);
    glStencilFunc(GL_EQUAL, 0, 0xff);
    full(0, 1, 1, 1, 1);
    expect_region(-1, -1, 1, 1, rgba(0xff, 0xff, 0xff, 0xff), rgba(0, 0, 0, 0xff));
    glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glStencilFunc(GL_EQUAL, 0xf3, 0xff);
    full(0, 1, 1, 1, 1);
    expect_region(-1, -1, 1, 1, rgba(0xff, 0xff, 0xff, 0xff), rgba(0, 0, 0, 0xff));
    // Masks read as floats are unsigned; as integers, all ones is -1.
    glStencilMask(0xffffffffu);
    glStencilFunc(GL_EQUAL, 0, 0xffffffffu);
    GLfloat mask_float = 0;
    GLint mask_integer = 0;
    glGetFloatv(GL_STENCIL_WRITEMASK, &mask_float);
    EXPECT(mask_float == 4294967295.0f);
    glGetFloatv(GL_STENCIL_VALUE_MASK, &mask_float);
    EXPECT(mask_float == 4294967295.0f);
    glGetIntegerv(GL_STENCIL_BACK_WRITEMASK, &mask_integer);
    EXPECT(mask_integer == -1);
    glStencilMask(0xff);
    // INVERT, DECR and the wrapping forms on a fresh stencil.
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glStencilFunc(GL_ALWAYS, 0, 0xff);
    glStencilOp(GL_KEEP, GL_KEEP, GL_DECR_WRAP);       // 0 -> 255
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    full(0, 0, 0, 0, 1);
    glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);          // 255 -> 0 on the left
    draw_rect(-1, -1, 0, 1, 0, 0, 0, 0, 1, 0);
    glStencilOp(GL_KEEP, GL_KEEP, GL_DECR);            // 0 stays 0 on the left (clamped)
    draw_rect(-1, -1, 0, 1, 0, 0, 0, 0, 1, 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glStencilFunc(GL_EQUAL, 255, 0xff);
    full(0, 1, 0, 0, 1);
    expect_region(0, -1, 1, 1, rgba(0xff, 0, 0, 0xff), rgba(0, 0, 0, 0xff));
    glDisable(GL_STENCIL_TEST);

    // A partly masked color clear: green held back.
    clear_to(0, u(0x40), 0, 1);
    glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_TRUE);
    glClearColor(1, 1, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    expect_all(rgba(0xff, 0x40, 0xff, 0xff));
    // Scissored too: only the left bottom quarter.
    glColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_FALSE);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, W / 2, H / 2);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    expect_region(-1, -1, 0, 0, rgba(0xff, 0, 0xff, 0xff), rgba(0xff, 0x40, 0xff, 0xff));

    // Culling: GL_FRONT culls counter-clockwise triangles; GL_FRONT_AND_BACK all; a clockwise front face.
    glEnable(GL_CULL_FACE);
    clear_to(0, 0, 0, 1);
    glCullFace(GL_FRONT);
    draw_rect(-1, -1, 0, 1, 0, 1, 0, 0, 1, 0);
    draw_rect(0, -1, 1, 1, 0, 0, 1, 0, 1, 1);
    expect_region(0, -1, 1, 1, rgba(0, 0xff, 0, 0xff), rgba(0, 0, 0, 0xff));
    clear_to(0, 0, 0, 1);
    glCullFace(GL_FRONT_AND_BACK);
    draw_rect(-1, -1, 0, 1, 0, 1, 0, 0, 1, 0);
    draw_rect(0, -1, 1, 1, 0, 0, 1, 0, 1, 1);
    expect_all(rgba(0, 0, 0, 0xff));
    clear_to(0, 0, 0, 1);
    glCullFace(GL_BACK);
    glFrontFace(GL_CW);
    draw_rect(-1, -1, 0, 1, 0, 1, 0, 0, 1, 0);         // counter-clockwise: now a back face
    draw_rect(0, -1, 1, 1, 0, 0, 1, 0, 1, 1);
    expect_region(0, -1, 1, 1, rgba(0, 0xff, 0, 0xff), rgba(0, 0, 0, 0xff));
    glFrontFace(GL_CCW);
    glDisable(GL_CULL_FACE);

    // Queries.
    GLint v[4];
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
    glGetIntegerv(GL_BLEND_SRC_RGB, v);
    EXPECT(v[0] == GL_SRC_ALPHA);
    glGetIntegerv(GL_BLEND_DST_RGB, v);
    EXPECT(v[0] == GL_ONE_MINUS_SRC_ALPHA);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, v);
    EXPECT(v[0] == GL_ONE);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, v);
    EXPECT(v[0] == GL_FUNC_ADD);
    glGetIntegerv(GL_DEPTH_FUNC, v);
    EXPECT(v[0] == GL_LESS);
    glGetIntegerv(GL_STENCIL_VALUE_MASK, v);
    EXPECT(v[0] == 0xff);
    glStencilMaskSeparate(GL_BACK, 0xffffffff);
    glGetIntegerv(GL_STENCIL_BACK_WRITEMASK, v);
    EXPECT(v[0] == -1);
    glGetIntegerv(GL_STENCIL_BACK_FUNC, v);
    EXPECT(v[0] == GL_EQUAL);
    glGetIntegerv(GL_STENCIL_BACK_REF, v);
    EXPECT(v[0] == 255);
    glGetIntegerv(GL_CULL_FACE_MODE, v);
    EXPECT(v[0] == GL_BACK);
    glGetIntegerv(GL_FRONT_FACE, v);
    EXPECT(v[0] == GL_CCW);
    GLfloat f[4];
    glGetFloatv(GL_POLYGON_OFFSET_UNITS, f);
    EXPECT(f[0] == -8);
    glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, f);
    EXPECT(f[0] == 1 && f[1] == 1);
    glLineWidth(2);
    glGetFloatv(GL_LINE_WIDTH, f);
    EXPECT(f[0] == 2);
    glGetFloatv(GL_BLEND_COLOR, f);
    EXPECT(f[0] == u(0x20) && f[3] == u(0x60));
    glHint(GL_GENERATE_MIPMAP_HINT, GL_NICEST);
    glGetIntegerv(GL_GENERATE_MIPMAP_HINT, v);
    EXPECT(v[0] == GL_NICEST);
    EXPECT(glGetError() == GL_NO_ERROR);

    glBlendFunc(GL_ONE, GL_SRC_ALPHA_SATURATE);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glBlendEquation(GL_ONE);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glDepthFunc(GL_ONE);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glStencilOp(GL_KEEP, GL_KEEP, 0x1234);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glStencilFuncSeparate(GL_ONE, GL_EQUAL, 0, 0);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glCullFace(GL_ONE);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glFrontFace(GL_ONE);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glLineWidth(0);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glHint(GL_ONE, GL_NICEST);
    EXPECT(glGetError() == GL_INVALID_ENUM);

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, context) && eglDestroySurface(display, surface) && eglTerminate(display));
    printf("gl state: ok\n");
    return 0;
}
