// GL 4.1's viewport arrays and vertex attributes of doubles: what KHR-GL41 leaves: programs that pick a
// viewport and programs that do not in one pass, the commands that set every viewport after ones that set one, and doubles
// read at every place an array may have them.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected 0x%x\n", __FILE__, __LINE__, e, (wanted)); exit(1); } } while (0)
#define NO_ERROR() ERROR_IS(GL_NO_ERROR)
#define PROC(ret, name, ...) typedef ret (*name##_proc)(__VA_ARGS__); static name##_proc name
typedef double GLdouble;
#define GL_DOUBLE 0x140A
PROC(void, glViewportIndexedf, GLuint, GLfloat, GLfloat, GLfloat, GLfloat);
PROC(void, glScissorIndexed, GLuint, GLint, GLint, GLsizei, GLsizei);
PROC(void, glDepthRangeIndexed, GLuint, GLdouble, GLdouble);
PROC(void, glGetFloati_v, GLenum, GLuint, GLfloat *);
PROC(void, glVertexAttribLPointer, GLuint, GLint, GLenum, GLsizei, const void *);
PROC(void, glVertexAttribL4d, GLuint, GLdouble, GLdouble, GLdouble, GLdouble);
#define SIZE 32

static GLuint shader_of(GLenum kind, const char *text) {
    GLuint shader = glCreateShader(kind);
    char log[4096] = "";
    GLint status = 0;
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    glGetShaderInfoLog(shader, sizeof log, NULL, log);
    if (!status) { fprintf(stderr, "compile failed:\n%s\n%s\n", log, text); exit(1); }
    return shader;
}

static GLuint linked_program(const char *vs, const char *gs, const char *fs) {
    GLuint program = glCreateProgram();
    char log[4096] = "";
    GLint status = 0;
    glAttachShader(program, shader_of(GL_VERTEX_SHADER, vs));
    if (gs) glAttachShader(program, shader_of(GL_GEOMETRY_SHADER, gs));
    glAttachShader(program, shader_of(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (!status) { fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    return program;
}

static void pixel_is(int x, int y, int r, int g, int b, int line) {
    uint8_t p[4];
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    if (abs(p[0] - r) > 1 || abs(p[1] - g) > 1 || abs(p[2] - b) > 1) {
        fprintf(stderr, "line %d: pixel %d, %d is %d %d %d, expected %d %d %d\n", line, x, y, p[0], p[1], p[2], r, g, b);
        exit(1);
    }
}

static const char *corner = "#version 410 core\n"
    "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }";
static const char *picks = "#version 410 core\n"
    "layout(triangles, invocations = 16) in; layout(triangle_strip, max_vertices = 3) out;\n"
    "layout(location = 3) flat out int which;\n"
    "void main() { for (int k = 0; k < 3; k++) { gl_Position = gl_in[k].gl_Position; gl_ViewportIndex = gl_InvocationID; which = gl_InvocationID; EmitVertex(); } EndPrimitive(); }";
static const char *numbered = "#version 410 core\n"
    "layout(location = 3) flat in int number; out vec4 o; void main() { o = vec4(float(number) / 15.0, 1.0 - float(number) / 15.0, gl_FragCoord.z, 1); }";
static const char *plain = "#version 410 core\nout vec4 o; void main() { o = vec4(1, 1, 1, 1); }";

static void viewports(void) {
    GLuint many = linked_program(corner, picks, numbered), one = linked_program(corner, NULL, plain);
    GLfloat v[4];
    // Sixteen 8x8 cells, their numbers their viewports'; one is scissored away, one half so.
    for (int k = 0; k < 16; k++) {
        glViewportIndexedf(k, 8.0f * (k % 4), 8.0f * (k / 4), 8, 8);
        glDepthRangeIndexed(k, k / 15.0, k / 15.0);
    }
    glEnablei(GL_SCISSOR_TEST, 5);
    glScissorIndexed(5, 0, 0, 0, 0);
    glEnablei(GL_SCISSOR_TEST, 6);
    glScissorIndexed(6, 16, 8, 4, 8);
    EXPECT(!glIsEnabled(GL_SCISSOR_TEST) && glIsEnabledi(GL_SCISSOR_TEST, 6) && !glIsEnabledi(GL_SCISSOR_TEST, 7));
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(many);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    NO_ERROR();
    for (int k = 0; k < 16; k++) {
        int at = k * 17, left = k == 5 ? 0 : 1, right = k == 5 || k == 6 ? 0 : 1;
        pixel_is(8 * (k % 4) + 1, 8 * (k / 4) + 6, left * at, left * (255 - at), left * at, __LINE__);
        pixel_is(8 * (k % 4) + 6, 8 * (k / 4) + 1, right * at, right * (255 - at), right * at, __LINE__);
    }
    // In one pass: a program that picks none takes the first viewport, and one that picks takes them all again.
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(one);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glUseProgram(many);
    glViewportIndexedf(0, 0, 0, 4, 4);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glUseProgram(one);
    glViewportIndexedf(0, 0, 4, 4, 4);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    NO_ERROR();
    pixel_is(1, 1, 0, 255, 0, __LINE__);
    pixel_is(1, 6, 255, 255, 255, __LINE__);
    pixel_is(6, 1, 255, 255, 255, __LINE__);
    pixel_is(12, 12, 0, 0, 0, __LINE__);
    pixel_is(28, 28, 255, 0, 255, __LINE__);
    // glViewport and its kin set them all.
    glViewport(8, 8, 16, 16);
    glDepthRangef(0.2f, 0.2f);
    glEnable(GL_SCISSOR_TEST);
    glScissor(8, 8, 8, 16);
    glGetFloati_v(GL_VIEWPORT, 9, v);
    EXPECT(v[0] == 8 && v[1] == 8 && v[2] == 16 && v[3] == 16 && glIsEnabledi(GL_SCISSOR_TEST, 7));
    glDisable(GL_SCISSOR_TEST);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glUseProgram(many);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    NO_ERROR();
    pixel_is(12, 12, 255, 0, 51, __LINE__);
    pixel_is(20, 12, 0, 0, 0, __LINE__);
    pixel_is(4, 4, 0, 0, 0, __LINE__);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, SIZE, SIZE);
    glDepthRangef(0, 1);
    glViewportIndexedf(16, 0, 0, 1, 1);
    ERROR_IS(GL_INVALID_VALUE);
}

// Each input's values are compared in the shader, exactly: a vertex that finds one wrong goes nowhere.
static const char *doubles = "#version 410 core\n"
    "layout(location = 1) in dmat3x4 m; layout(location = 7) in double d[2]; layout(location = 5) in dvec3 v; in dvec4 held;\n"
    "bool right(dvec4 a, double from) { return a == dvec4(from, from + 1.0lf, from + 2.0lf, from + 3.0lf) * 1.1lf; }\n"
    "void main() { double n = double(gl_VertexID) * 100.0lf;\n"
    "    bool ok = right(m[0], n) && right(m[1], n + 4.0lf) && right(m[2], n + 8.0lf) && right(dvec4(v, (n + 15.0lf) * 1.1lf), n + 12.0lf)\n"
    "        && d[0] == (n + 16.0lf) * 1.1lf && d[1] == (n + 17.0lf) * 1.1lf && held == dvec4(1.1lf, -2.2lf, 3.3lf, 1e300lf);\n"
    "    gl_Position = ok ? vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1) : vec4(0, 0, -9, 1); }";

static void double_inputs(void) {
    GLuint program = linked_program(doubles, NULL, plain), buffer;
    glUseProgram(program);
    EXPECT(glGetAttribLocation(program, "d") == 7 && glGetAttribLocation(program, "d[0]") == 7 && glGetAttribLocation(program, "d[1]") == 8 &&
        glGetAttribLocation(program, "d[2]") == -1 && glGetAttribLocation(program, "v[0]") == -1);
    // Tightly packed, padded, and off every alignment.
    static const int strides[3] = {144, 160, 149}, starts[3] = {0, 8, 3};
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    for (int k = 0; k < 3; k++) {
        static uint8_t bytes[1024];
        for (int vertex = 0; vertex < 3; vertex++)
            for (int j = 0; j < 18; j++) {
                double x = (vertex * 100.0 + j) * 1.1;
                memcpy(bytes + starts[k] + vertex * strides[k] + 8 * j, &x, 8);
            }
        glBufferData(GL_ARRAY_BUFFER, sizeof bytes, bytes, GL_STATIC_DRAW);
        const int places[6] = {1, 2, 3, 5, 7, 8}, sizes[6] = {4, 4, 4, 3, 1, 1}, froms[6] = {0, 4, 8, 12, 16, 17};
        for (int a = 0; a < 6; a++) {
            glVertexAttribLPointer(places[a], sizes[a], GL_DOUBLE, strides[k], (const void *)(uintptr_t)(starts[k] + 8 * froms[a]));
            glEnableVertexAttribArray(places[a]);
        }
        glVertexAttribL4d(glGetAttribLocation(program, "held"), 1.1, -2.2, 3.3, 1e300);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        NO_ERROR();
        pixel_is(16, 16, 255, 255, 255, __LINE__);
        // One double changed in its last bit is seen.
        glVertexAttribL4d(glGetAttribLocation(program, "held"), 1.1, -2.2, 3.3000000000000003, 1e300);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        pixel_is(16, 16, 0, 0, 0, __LINE__);
    }
    glVertexAttribLPointer(1, 4, GL_FLOAT, 0, NULL);
    ERROR_IS(GL_INVALID_ENUM);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glViewportIndexedf = (glViewportIndexedf_proc)eglGetProcAddress("glViewportIndexedf");
    EXPECT(glViewportIndexedf);
    glScissorIndexed = (glScissorIndexed_proc)eglGetProcAddress("glScissorIndexed");
    EXPECT(glScissorIndexed);
    glDepthRangeIndexed = (glDepthRangeIndexed_proc)eglGetProcAddress("glDepthRangeIndexed");
    EXPECT(glDepthRangeIndexed);
    glGetFloati_v = (glGetFloati_v_proc)eglGetProcAddress("glGetFloati_v");
    EXPECT(glGetFloati_v);
    glVertexAttribLPointer = (glVertexAttribLPointer_proc)eglGetProcAddress("glVertexAttribLPointer");
    EXPECT(glVertexAttribLPointer);
    glVertexAttribL4d = (glVertexAttribL4d_proc)eglGetProcAddress("glVertexAttribL4d");
    EXPECT(glVertexAttribL4d);
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, SIZE, SIZE);
    viewports();
    double_inputs();
    eglTerminate(display);
    puts("gl_viewports: ok");
    return 0;
}
