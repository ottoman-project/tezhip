// GL 4.0's tessellation without a control stage: patches of the draw's size passed on whole, at the
// levels glPatchParameterfv sets.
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
PROC(void, glPatchParameterfv, GLenum, const GLfloat *);
#define SIZE 32

static GLuint linked_program(const char *vs, const char *tes, const char *fs) {
    const char *texts[3] = {vs, tes, fs};
    const GLenum kinds[3] = {GL_VERTEX_SHADER, GL_TESS_EVALUATION_SHADER, GL_FRAGMENT_SHADER};
    GLuint program = glCreateProgram();
    char log[4096] = "";
    GLint status = 0;
    for (int k = 0; k < 3; k++) {
        GLuint shader = glCreateShader(kinds[k]);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        if (!status) { fprintf(stderr, "compile failed:\n%s\n%s\n", log, texts[k]); exit(1); }
        glAttachShader(program, shader);
    }
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (!status) { fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    return program;
}

static const char *vs = "#version 400 core\n"
    "struct S { float r; vec2 gb[2]; };\n"
    "out vec4 tint; flat out int number; out mat2 many; out Block { S s; noperspective vec3 v; };\n"
    "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, (gl_VertexID >> 1) & 1) * 2.0 - 1.0, 0, 1); tint = vec4(0.25);\n"
    "    number = gl_VertexID; many = mat2(0.5, 0, 0, 0.125); s.r = 0.5; s.gb[0] = vec2(0); s.gb[1] = vec2(0.25, 0.75); v = vec3(0, 0, 0.125); }";
static const char *quads = "#version 400 core\n"
    "layout(quads, equal_spacing, ccw) in;\n"
    "struct S { float r; vec2 gb[2]; };\n"
    "in vec4 tint[]; flat in int number[]; in mat2 many[]; in Block { S s; noperspective vec3 v; } b[]; out vec4 c;\n"
    "void main() { vec2 t = gl_TessCoord.xy; gl_Position = mix(mix(gl_in[0].gl_Position, gl_in[1].gl_Position, t.x), mix(gl_in[2].gl_Position, gl_in[3].gl_Position, t.x), t.y);\n"
    "    bool right = number[3] == number[0] + 3 && gl_PatchVerticesIn == 4 && gl_in.length() >= 4;\n"
    "    c = right ? vec4(tint[1].r + many[2][0].x, b[3].s.gb[1].x, b[1].s.gb[1].y + b[2].v.b, 1) : vec4(0); }";
static const char *triangles = "#version 400 core\n"
    "layout(triangles) in; out vec4 c;\n"
    "void main() { gl_Position = gl_TessCoord.x * gl_in[0].gl_Position + gl_TessCoord.y * gl_in[1].gl_Position + gl_TessCoord.z * gl_in[2].gl_Position;\n"
    "    c = gl_PatchVerticesIn == 3 ? vec4(0, 1, 0, 1) : vec4(1, 0, 0, 1); }";
static const char *fs = "#version 400 core\nin vec4 c; out vec4 o;\nvoid main() { o = c; }";

// The primitives a draw of `count` patch vertices makes.
static GLuint drawn(GLsizei count) {
    GLuint query, made = 0;
    glGenQueries(1, &query);
    glClear(GL_COLOR_BUFFER_BIT);
    glBeginQuery(GL_PRIMITIVES_GENERATED, query);
    glDrawArrays(GL_PATCHES, 0, count);
    glEndQuery(GL_PRIMITIVES_GENERATED);
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &made);
    glDeleteQueries(1, &query);
    NO_ERROR();
    return made;
}

static void pixel_is(int x, int y, int r, int g, int b, int line) {
    uint8_t p[4];
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    if (abs(p[0] - r) > 1 || abs(p[1] - g) > 1 || abs(p[2] - b) > 1) {
        fprintf(stderr, "line %d: pixel %d, %d is %d %d %d, expected %d %d %d\n", line, x, y, p[0], p[1], p[2], r, g, b);
        exit(1);
    }
}

static void levels(float outer, float inner) {
    const float o[4] = {outer, outer, outer, outer}, i[2] = {inner, inner};
    glPatchParameterfv(0x8E74, o);                    // GL_PATCH_DEFAULT_OUTER_LEVEL
    glPatchParameterfv(0x8E73, i);                    // GL_PATCH_DEFAULT_INNER_LEVEL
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
    EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glPatchParameterfv = (glPatchParameterfv_proc)eglGetProcAddress("glPatchParameterfv");
    EXPECT(glPatchParameterfv);
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, SIZE, SIZE);
    GLuint program = linked_program(vs, quads, fs);
    GLint count = 0;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &count);
    EXPECT(count == 0);                               // the levels are no uniform of the program
    glGetProgramiv(program, GL_TESS_CONTROL_OUTPUT_VERTICES, &count);
    ERROR_IS(GL_INVALID_OPERATION);
    glUseProgram(program);
    glPatchParameteri(GL_PATCH_VERTICES, 4);
    EXPECT(drawn(4) == 2);                            // the levels are 1 at first
    pixel_is(3, 28, 191, 64, 223, __LINE__);
    pixel_is(28, 3, 191, 64, 223, __LINE__);
    levels(3, 3);
    EXPECT(drawn(8) == 36);
    pixel_is(16, 16, 191, 64, 223, __LINE__);
    levels(5, 5);
    EXPECT(drawn(4) == 50);
    levels(0, 5);
    EXPECT(drawn(4) == 0);                            // an outer level of 0 culls the patch
    pixel_is(16, 16, 0, 0, 0, __LINE__);
    GLuint other = linked_program(vs, triangles, fs);
    glUseProgram(other);
    levels(1, 1);
    glPatchParameteri(GL_PATCH_VERTICES, 3);
    EXPECT(drawn(3) == 1);
    pixel_is(3, 3, 0, 255, 0, __LINE__);
    pixel_is(28, 28, 0, 0, 0, __LINE__);
    glPatchParameteri(GL_PATCH_VERTICES, 4);
    EXPECT(drawn(4) == 1);
    pixel_is(3, 3, 255, 0, 0, __LINE__);
    eglTerminate(display);
    puts("gl_patches: ok");
    return 0;
}
