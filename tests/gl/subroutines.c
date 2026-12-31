// GL 4.0's shader subroutines in a core context: selections in both stages of a program, arrays of
// subroutine uniforms, out parameters, calls from subroutines and by name, the queries, the errors, and selections reset
// when a program is made current.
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
PROC(GLint, glGetSubroutineUniformLocation, GLuint, GLenum, const GLchar *);
PROC(GLuint, glGetSubroutineIndex, GLuint, GLenum, const GLchar *);
PROC(void, glGetActiveSubroutineUniformiv, GLuint, GLenum, GLuint, GLenum, GLint *);
PROC(void, glGetActiveSubroutineUniformName, GLuint, GLenum, GLuint, GLsizei, GLsizei *, GLchar *);
PROC(void, glGetActiveSubroutineName, GLuint, GLenum, GLuint, GLsizei, GLsizei *, GLchar *);
PROC(void, glUniformSubroutinesuiv, GLenum, GLsizei, const GLuint *);
PROC(void, glGetUniformSubroutineuiv, GLenum, GLint, GLuint *);
PROC(void, glGetProgramStageiv, GLuint, GLenum, GLenum, GLint *);
enum { ACTIVE_SUBROUTINES = 0x8DE5, ACTIVE_UNIFORMS = 0x8DE6, MAX_SUBROUTINES = 0x8DE7, MAX_LOCATIONS = 0x8DE8, UNIFORM_LOCATIONS = 0x8E47,
    SUBROUTINE_LENGTH = 0x8E48, SUBROUTINE_UNIFORM_LENGTH = 0x8E49, NUM_COMPATIBLE = 0x8E4A, COMPATIBLE = 0x8E4B, SIZE_OF_UNIFORM = 0x8A38,
    NAME_LENGTH = 0x8A39 };

static GLuint linked_program(const char *vs, const char *fs, int links) {
    const char *texts[2] = {vs, fs};
    GLuint program = glCreateProgram();
    char log[4096] = "";
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        GLint status = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        if (!status) { fprintf(stderr, "compile failed:\n%s\n%s\n", log, texts[k]); exit(1); }
        glAttachShader(program, shader);
    }
    glLinkProgram(program);
    GLint status = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (status != links) { fprintf(stderr, "link %d, expected %d:\n%s\n", status, links, log); exit(1); }
    return program;
}

// The vertex stage's `pick` is of another type than the fragment stage's.
static const char *vs = "#version 400 core\n"
    "subroutine void place(in vec2 p, out vec4 at);\n"
    "subroutine uniform place pick;\n"
    "subroutine(place) void whole(in vec2 p, out vec4 at) { at = vec4(p, 0, 1); }\n"
    "subroutine(place) void left(in vec2 p, out vec4 at) { at = vec4(p.x * 0.5 - 0.5, p.y, 0, 1); }\n"
    "void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0; pick(p, gl_Position); }";
static const char *fs = "#version 400 core\n"
    "out vec4 c; uniform float level; uniform int count;\n"
    "subroutine vec4 paint(float k);\n"
    "subroutine void change(inout vec4 v);\n"
    "subroutine uniform paint pick;\n"
    "subroutine uniform change many[3];\n"
    "subroutine uniform paint unused;\n"
    "subroutine(paint) vec4 red(float k) { return vec4(k, 0, 0, 1); }\n"
    "subroutine(paint) vec4 green(float k) { return vec4(0, k, 0, 1); }\n"
    "subroutine(change) void keep(inout vec4 v) { }\n"
    "subroutine(change) void half_of(inout vec4 v) { v.rgb *= 0.5; }\n"
    "subroutine(change) void add_blue(inout vec4 v) { v += green(0.0).rrgr + vec4(0, 0, 0.25, 0); v.b += pick(1.0).r * 0.25; }\n"
    "void main() { vec4 v = pick(level); for (int i = 0; i < count; i++) many[i](v); if (many.length() == 3) c = v; }";

static void pixel_is(int x, int r, int g, int b, int line) {
    uint8_t p[4];
    glReadPixels(x, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    if (abs(p[0] - r) > 1 || abs(p[1] - g) > 1 || abs(p[2] - b) > 1) {
        fprintf(stderr, "line %d: pixel %d is %d %d %d, expected %d %d %d\n", line, x, p[0], p[1], p[2], r, g, b);
        exit(1);
    }
}
#define PIXEL(x, r, g, b) pixel_is(x, r, g, b, __LINE__)

static void draw(void) {
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    NO_ERROR();
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EGLint size[] = {EGL_WIDTH, 8, EGL_HEIGHT, 8, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
#define LOAD(name) name = (name##_proc)eglGetProcAddress(#name); EXPECT(name)
    LOAD(glGetSubroutineUniformLocation); LOAD(glGetSubroutineIndex); LOAD(glGetActiveSubroutineUniformiv); LOAD(glGetActiveSubroutineUniformName);
    LOAD(glGetActiveSubroutineName); LOAD(glUniformSubroutinesuiv); LOAD(glGetUniformSubroutineuiv); LOAD(glGetProgramStageiv);
    GLint n = 0;
    glGetIntegerv(MAX_SUBROUTINES, &n);
    EXPECT(n == 256);
    glGetIntegerv(MAX_LOCATIONS, &n);
    EXPECT(n == 1024);
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, 8, 8);
    GLuint index = 0;
    glGetUniformSubroutineuiv(GL_VERTEX_SHADER, 0, &index);
    ERROR_IS(GL_INVALID_OPERATION);                   // no program
    GLuint program = linked_program(vs, fs, 1);

    // The queries.
    glGetProgramStageiv(program, GL_FRAGMENT_SHADER, ACTIVE_SUBROUTINES, &n);
    EXPECT(n == 5);
    glGetProgramStageiv(program, GL_FRAGMENT_SHADER, ACTIVE_UNIFORMS, &n);
    EXPECT(n == 2);
    glGetProgramStageiv(program, GL_FRAGMENT_SHADER, UNIFORM_LOCATIONS, &n);
    EXPECT(n == 4);
    glGetProgramStageiv(program, GL_FRAGMENT_SHADER, SUBROUTINE_LENGTH, &n);
    EXPECT(n == 9);
    glGetProgramStageiv(program, GL_FRAGMENT_SHADER, SUBROUTINE_UNIFORM_LENGTH, &n);
    EXPECT(n == 8);
    glGetProgramStageiv(program, GL_GEOMETRY_SHADER, ACTIVE_SUBROUTINES, &n);
    EXPECT(n == 0);
    glGetProgramStageiv(program, GL_FRAGMENT_SHADER, GL_LINK_STATUS, &n);
    ERROR_IS(GL_INVALID_ENUM);
    glGetProgramStageiv(program, GL_TEXTURE_2D, ACTIVE_SUBROUTINES, &n);
    ERROR_IS(GL_INVALID_ENUM);
    GLuint red = glGetSubroutineIndex(program, GL_FRAGMENT_SHADER, "red"), green = glGetSubroutineIndex(program, GL_FRAGMENT_SHADER, "green");
    GLuint keep = glGetSubroutineIndex(program, GL_FRAGMENT_SHADER, "keep"), half = glGetSubroutineIndex(program, GL_FRAGMENT_SHADER, "half_of");
    GLuint blue = glGetSubroutineIndex(program, GL_FRAGMENT_SHADER, "add_blue");
    EXPECT(red < 5 && green < 5 && keep < 5 && half < 5 && blue < 5 && red != green);
    EXPECT(glGetSubroutineIndex(program, GL_VERTEX_SHADER, "red") == GL_INVALID_INDEX && glGetSubroutineIndex(program, GL_FRAGMENT_SHADER, "main") == GL_INVALID_INDEX);
    GLint pick = glGetSubroutineUniformLocation(program, GL_FRAGMENT_SHADER, "pick"), many = glGetSubroutineUniformLocation(program, GL_FRAGMENT_SHADER, "many");
    EXPECT(pick >= 0 && many >= 0 && glGetSubroutineUniformLocation(program, GL_VERTEX_SHADER, "pick") == 0);
    EXPECT(glGetSubroutineUniformLocation(program, GL_FRAGMENT_SHADER, "many[0]") == many && glGetSubroutineUniformLocation(program, GL_FRAGMENT_SHADER, "many[2]") == many + 2);
    EXPECT(glGetSubroutineUniformLocation(program, GL_FRAGMENT_SHADER, "many[3]") == -1 && glGetSubroutineUniformLocation(program, GL_FRAGMENT_SHADER, "unused") == -1);
    EXPECT(glGetUniformLocation(program, "pick") == -1);
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &n);
    EXPECT(n == 2);                                   // level and count
    for (GLuint k = 0; k < 2; k++) {
        char name[16];
        GLsizei length = 0;
        GLint compatible[5] = {-1, -1, -1, -1, -1}, elements = 0;
        glGetActiveSubroutineUniformName(program, GL_FRAGMENT_SHADER, k, sizeof name, &length, name);
        glGetActiveSubroutineUniformiv(program, GL_FRAGMENT_SHADER, k, NUM_COMPATIBLE, &n);
        glGetActiveSubroutineUniformiv(program, GL_FRAGMENT_SHADER, k, COMPATIBLE, compatible);
        glGetActiveSubroutineUniformiv(program, GL_FRAGMENT_SHADER, k, SIZE_OF_UNIFORM, &elements);
        if (!strcmp(name, "pick")) EXPECT(n == 2 && elements == 1 && length == 4 && (compatible[0] == (GLint)red || compatible[0] == (GLint)green) && compatible[2] == -1);
        else EXPECT(!strcmp(name, "many[0]") && n == 3 && elements == 3 && compatible[3] == -1);
        glGetActiveSubroutineUniformiv(program, GL_FRAGMENT_SHADER, k, NAME_LENGTH, &n);
        EXPECT(n == length + 1);
    }
    char cut[4];
    GLsizei length = 0;
    glGetActiveSubroutineName(program, GL_FRAGMENT_SHADER, green, sizeof cut, &length, cut);
    EXPECT(length == 3 && !strcmp(cut, "gre"));
    NO_ERROR();
    glGetActiveSubroutineName(program, GL_FRAGMENT_SHADER, 5, sizeof cut, &length, cut);
    ERROR_IS(GL_INVALID_VALUE);

    // Selections and their draws.
    glUseProgram(program);
    glUniform1f(glGetUniformLocation(program, "level"), 1);
    GLint count = glGetUniformLocation(program, "count");
    glUniform1i(count, 0);
    GLuint whole = glGetSubroutineIndex(program, GL_VERTEX_SHADER, "whole"), left = glGetSubroutineIndex(program, GL_VERTEX_SHADER, "left");
    GLuint chosen[4];
    for (int k = 0; k < 3; k++) chosen[many + k] = keep;
    chosen[pick] = green;
    glUniformSubroutinesuiv(GL_FRAGMENT_SHADER, 4, chosen);
    glUniformSubroutinesuiv(GL_VERTEX_SHADER, 1, &whole);
    draw();
    PIXEL(1, 0, 255, 0);
    PIXEL(6, 0, 255, 0);
    glUniformSubroutinesuiv(GL_VERTEX_SHADER, 1, &left);
    chosen[pick] = red;
    glUniformSubroutinesuiv(GL_FRAGMENT_SHADER, 4, chosen);
    draw();
    PIXEL(1, 255, 0, 0);
    PIXEL(6, 0, 0, 0);
    glUniform1i(count, 3);
    chosen[many + 1] = blue;
    chosen[many + 2] = half;
    glUniformSubroutinesuiv(GL_FRAGMENT_SHADER, 4, chosen);
    draw();
    PIXEL(1, 128, 0, 64);
    // Two draws of one pass with selections of their own.
    glClear(GL_COLOR_BUFFER_BIT);
    glUniform1i(count, 0);
    glUniformSubroutinesuiv(GL_VERTEX_SHADER, 1, &whole);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glUniformSubroutinesuiv(GL_VERTEX_SHADER, 1, &left);
    chosen[pick] = green;
    glUniformSubroutinesuiv(GL_FRAGMENT_SHADER, 4, chosen);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    PIXEL(1, 0, 255, 0);
    PIXEL(6, 255, 0, 0);

    // Errors leave the selection as it was.
    glGetUniformSubroutineuiv(GL_FRAGMENT_SHADER, pick, &index);
    EXPECT(index == green);
    glUniformSubroutinesuiv(GL_FRAGMENT_SHADER, 3, chosen);
    ERROR_IS(GL_INVALID_VALUE);
    GLuint bad[4];
    memcpy(bad, chosen, sizeof bad);
    bad[pick] = keep;
    glUniformSubroutinesuiv(GL_FRAGMENT_SHADER, 4, bad);
    ERROR_IS(GL_INVALID_OPERATION);
    bad[pick] = 5;
    glUniformSubroutinesuiv(GL_FRAGMENT_SHADER, 4, bad);
    ERROR_IS(GL_INVALID_VALUE);
    glGetUniformSubroutineuiv(GL_FRAGMENT_SHADER, 4, &index);
    ERROR_IS(GL_INVALID_VALUE);
    glGetUniformSubroutineuiv(GL_FRAGMENT_SHADER, pick, &index);
    EXPECT(index == green);

    // Made current again, a program's selections are its uniforms' first functions.
    glUseProgram(program);
    glGetUniformSubroutineuiv(GL_FRAGMENT_SHADER, pick, &index);
    EXPECT(index == (red < green ? red : green));
    draw();
    PIXEL(6, 255, 0, 0);
    PIXEL(1, 255, 0, 0);

    // A type without functions, and a recursion through a selection, do not link.
    linked_program(vs, "#version 400 core\nout vec4 c; subroutine vec4 t(); subroutine uniform t u; void main() { c = u(); }", 0);
    linked_program(vs, "#version 400 core\nout vec4 c; subroutine vec4 t(); subroutine uniform t u; subroutine(t) vec4 a() { return u(); } void main() { c = u(); }", 0);
    NO_ERROR();
    eglTerminate(display);
    puts("gl_subroutines: ok");
    return 0;
}
