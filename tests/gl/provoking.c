// Tezhip's provoking vertex for flat outputs, in ES 3.0 and GL 3.3 core contexts,
// every pixel checked against an image computed here. Each cell (4 by 3 pixels) holds two
// triangles split along a diagonal no pixel center lies on, each colored by its provoking vertex's flat id:
// - ES 3.0 (the last vertex): lists, strips and fans without indices; lists of 16-bit indices from a buffer, strips of
//   32-bit indices restarted, fans of 8-bit client indices, an instanced strip; a line strip (its segments' inner pixels);
// - GL 3.3 core: glProvokingVertex's first vertex convention (a fan's triangles from their second vertex), then the last.
// Metal rotates the draws of pipelines whose fragment stage reads flat inputs before their pass; host Vulkan's draws
// are rotated by the GL frontend.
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
#define W 32
#define H 48

// GL 3.2's (GL/glcorearb.h's).
#define GL_FIRST_VERTEX_CONVENTION_ 0x8E4D
#define GL_LAST_VERTEX_CONVENTION_ 0x8E4E
#define GL_PROVOKING_VERTEX_ 0x8E4F
typedef void (*ProvokingVertex)(GLenum);

static uint32_t expected[W * H];

// A flat id's color.
static uint32_t color_of(unsigned id) { return id | (100u << 8) | (200u << 16) | (255u << 24); }

static void clear(void) {
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    memset(expected, 0, sizeof expected);
}

// Cell (i, j) of corners A (x0, y0), B (x1, y0), C (x0, y1), D (x1, y1): split by B-C (`split` 0: the lower triangle A, B, C
// and the upper B, C, D) or by A-D (1: the lower-right A, B, D and the upper-left A, D, C), colored `lower` and `upper`.
static void cell(int i, int j, int split, uint32_t lower, uint32_t upper) {
    for (int ly = 0; ly < 3; ly++)
        for (int lx = 0; lx < 4; lx++) {
            // Twice the pixel center's place against the diagonal (never on it: 4 by 3 cells).
            int below = split == 0 ? 8 * ly + 6 * lx + 7 < 24 : 8 * ly + 1 < 6 * lx;
            expected[(3 * j + ly) * W + 4 * i + lx] = below ? lower : upper;
        }
}

static void check(int line) {
    uint32_t got[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum e = glGetError();
    if (e != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, e); exit(1); }
    for (int i = 0; i < W * H; i++)
        if (got[i] != expected[i]) {
            fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % W, i / W, got[i], expected[i]);
            exit(1);
        }
}

static GLuint program_of(const char *vs_text, const char *fs_text) {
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
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}

static const char *es3_vertex =
    "#version 300 es\n"
    "layout(location = 0) in vec2 corner;\n"
    "layout(location = 1) in uint id;\n"
    "flat out uint v;\n"
    "void main() { v = id; gl_Position = vec4(corner.x / 16.0 - 1.0, corner.y / 24.0 - 1.0, 0.0, 1.0); }\n";
static const char *es3_fragment =
    "#version 300 es\n"
    "precision mediump float;\n"
    "flat in highp uint v;\n"
    "out vec4 color;\n"
    "void main() { color = vec4(float(v), 100.0, 200.0, 255.0) / 255.0; }\n";
static const char *core_vertex =
    "#version 330 core\n"
    "layout(location = 0) in vec2 corner;\n"
    "layout(location = 1) in uint id;\n"
    "flat out uint v;\n"
    "void main() { v = id; gl_Position = vec4(corner.x / 16.0 - 1.0, corner.y / 24.0 - 1.0, 0.0, 1.0); }\n";
static const char *core_fragment =
    "#version 330 core\n"
    "flat in uint v;\n"
    "out vec4 color;\n"
    "void main() { color = vec4(float(v), 100.0, 200.0, 255.0) / 255.0; }\n";

// The vertex arrays: vertex k at `corners[k]` with flat id `ids[k]` (k * 7 + 11, below 256).
#define VERTICES 64
static float corners[VERTICES * 2];
static uint32_t ids[VERTICES];
static int used;

// Appends cell (i, j)'s corners in `order` (letters of A, B, C, D), returning the first vertex's number.
static int put(int i, int j, const char *order) {
    int first = used;
    for (const char *p = order; *p; p++) {
        int c = *p - 'A';
        corners[2 * used] = (float)(4 * i + 4 * (c % 2));
        corners[2 * used + 1] = (float)(3 * j + 3 * (c / 2));
        used++;
    }
    return first;
}

static unsigned id_of(int k) { return (unsigned)ids[k]; }

static void arrays(void) {
    for (int k = 0; k < VERTICES; k++) ids[k] = (uint32_t)(k * 7 + 11) % 256;
    GLuint buffers[2];
    glGenBuffers(2, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof ids, ids, GL_STATIC_DRAW);
    glVertexAttribIPointer(1, 1, GL_UNSIGNED_INT, 0, NULL);
    glEnableVertexAttribArray(1);
}

static void es3(void) {
    glUseProgram(program_of(es3_vertex, es3_fragment));
    GLuint vertex_array = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    used = 0;
    int list = put(0, 0, "ABCCBD");
    int strip = put(1, 0, "ABCD");
    int fan = put(2, 0, "ABDC");
    int quad = put(3, 0, "ABCD");          // for indices
    int restarted = put(0, 1, "ABCD");
    put(1, 1, "ABCD");
    int client = put(2, 1, "ABCD");
    int instanced = put(3, 1, "ABCD");
    int line = used;
    // A line strip along row 37's centers: (0, 37.5), (8, 37.5), (16, 37.5).
    for (int k = 0; k < 3; k++) { corners[2 * used] = (float)(8 * k); corners[2 * used + 1] = 37.5f; used++; }
    arrays();
    clear();
    // Without indices: a list, a strip, a fan.
    glDrawArrays(GL_TRIANGLES, list, 6);
    cell(0, 0, 0, color_of(id_of(list + 2)), color_of(id_of(list + 5)));
    glDrawArrays(GL_TRIANGLE_STRIP, strip, 4);
    cell(1, 0, 0, color_of(id_of(strip + 2)), color_of(id_of(strip + 3)));
    glDrawArrays(GL_TRIANGLE_FAN, fan, 4);
    // Fan triangles (A, B, D) and (A, D, C): their last vertices D and C.
    cell(2, 0, 1, color_of(id_of(fan + 2)), color_of(id_of(fan + 3)));
    // A list of 16-bit indices from a buffer: (B, C, A) and (D, B, C), their last A and C.
    const uint16_t list16[6] = {(uint16_t)(quad + 1), (uint16_t)(quad + 2), (uint16_t)quad, (uint16_t)(quad + 3), (uint16_t)(quad + 1),
        (uint16_t)(quad + 2)};
    GLuint elements = 0;
    glGenBuffers(1, &elements);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, elements);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof list16, list16, GL_STATIC_DRAW);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL);
    cell(3, 0, 0, color_of(id_of(quad)), color_of(id_of(quad + 2)));
    // A strip of 32-bit indices, restarted.
    glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    uint32_t strip32[9];
    for (int k = 0; k < 4; k++) { strip32[k] = (uint32_t)(restarted + k); strip32[5 + k] = (uint32_t)(restarted + 4 + k); }
    strip32[4] = 0xFFFFFFFFu;
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof strip32, strip32, GL_STATIC_DRAW);
    glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_INT, NULL);
    cell(0, 1, 0, color_of(id_of(restarted + 2)), color_of(id_of(restarted + 3)));
    cell(1, 1, 0, color_of(id_of(restarted + 6)), color_of(id_of(restarted + 7)));
    glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    // A fan of 8-bit client indices: C, A, B, D as the fan (C, A, B) and (C, B, D), their last B and D: B-C splits them.
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, corners);
    glEnableVertexAttribArray(0);
    glVertexAttribIPointer(1, 1, GL_UNSIGNED_INT, 0, ids);
    glEnableVertexAttribArray(1);
    const uint8_t fan8[4] = {(uint8_t)(client + 2), (uint8_t)client, (uint8_t)(client + 1), (uint8_t)(client + 3)};
    glDrawElements(GL_TRIANGLE_FAN, 4, GL_UNSIGNED_BYTE, fan8);
    cell(2, 1, 0, color_of(id_of(client + 1)), color_of(id_of(client + 3)));
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glBindVertexArray(vertex_array);
    // An instanced strip (one instance).
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, instanced, 4, 1);
    cell(3, 1, 0, color_of(id_of(instanced + 2)), color_of(id_of(instanced + 3)));
    check(__LINE__);
    // A line strip: each segment its last vertex's (the pixels between its ends; the ends' own may go either way).
    clear();
    glDrawArrays(GL_LINE_STRIP, line, 3);
    uint32_t got[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    NO_ERROR();
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint32_t g = got[y * W + x], first = color_of(id_of(line + 1)), second = color_of(id_of(line + 2));
            int inner_first = y == 37 && x >= 1 && x <= 6, inner_second = y == 37 && x >= 9 && x <= 14;
            if (inner_first) EXPECT(g == first);
            else if (inner_second) EXPECT(g == second);
            else if (y == 37) EXPECT(g == 0 || g == first || g == second);
            else EXPECT(g == 0);
        }
    glDeleteVertexArrays(1, &vertex_array);
    NO_ERROR();
}

static void core33(void) {
    ProvokingVertex provoking = (ProvokingVertex)eglGetProcAddress("glProvokingVertex");
    EXPECT(provoking != NULL);
    glUseProgram(program_of(core_vertex, core_fragment));
    GLuint vertex_array = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    used = 0;
    int strip = put(0, 0, "ABCD");
    int fan = put(1, 0, "ABDC");
    int list = put(2, 0, "ABCCBD");
    arrays();
    GLint value = 0;
    glGetIntegerv(GL_PROVOKING_VERTEX_, &value); EXPECT(value == GL_LAST_VERTEX_CONVENTION_);
    provoking(GL_FIRST_VERTEX_CONVENTION_);
    glGetIntegerv(GL_PROVOKING_VERTEX_, &value); EXPECT(value == GL_FIRST_VERTEX_CONVENTION_);
    clear();
    // First vertex convention: a strip's triangle i from vertex i, a fan's from vertex i + 1, a list's from its first.
    glDrawArrays(GL_TRIANGLE_STRIP, strip, 4);
    cell(0, 0, 0, color_of(id_of(strip)), color_of(id_of(strip + 1)));
    glDrawArrays(GL_TRIANGLE_FAN, fan, 4);
    cell(1, 0, 1, color_of(id_of(fan + 1)), color_of(id_of(fan + 2)));
    glDrawArrays(GL_TRIANGLES, list, 6);
    cell(2, 0, 0, color_of(id_of(list)), color_of(id_of(list + 3)));
    check(__LINE__);
    // The last again.
    provoking(GL_LAST_VERTEX_CONVENTION_);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, strip, 4);
    cell(0, 0, 0, color_of(id_of(strip + 2)), color_of(id_of(strip + 3)));
    glDrawArrays(GL_TRIANGLE_FAN, fan, 4);
    cell(1, 0, 1, color_of(id_of(fan + 2)), color_of(id_of(fan + 3)));
    check(__LINE__);
    provoking(GL_TRIANGLES);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glDeleteVertexArrays(1, &vertex_array);
    NO_ERROR();
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR | EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);

    const EGLint es3_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glViewport(0, 0, W, H);
    es3();
    // ES has no glProvokingVertex.
    ProvokingVertex provoking = (ProvokingVertex)eglGetProcAddress("glProvokingVertex");
    EXPECT(provoking != NULL);
    provoking(GL_FIRST_VERTEX_CONVENTION_);
    EXPECT(glGetError() == GL_INVALID_OPERATION);

    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
    glViewport(0, 0, W, H);
    core33();

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_provoking: ok");
    return 0;
}
