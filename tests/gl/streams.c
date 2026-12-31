// GL 4.0's transform feedback in a core context on Metal: gl_NextBuffer and gl_SkipComponents*, vertex
// streams captured to buffers of their own, primitive queries on each stream, and draws of what was captured
// (glDrawTransformFeedback, -Stream), counted by the frontend and by the GPU, in the pass that captured and after it.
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
PROC(void, glBeginQueryIndexed, GLenum, GLuint, GLuint);
PROC(void, glEndQueryIndexed, GLenum, GLuint);
PROC(void, glGetQueryIndexediv, GLenum, GLuint, GLenum, GLint *);
PROC(void, glDrawTransformFeedback, GLenum, GLuint);
PROC(void, glDrawTransformFeedbackStream, GLenum, GLuint, GLuint);
#define SIZE 32

static GLuint linked_program(const char *vs, const char *gs, const char *fs, const char *const *names, int count, GLenum mode, int links) {
    const char *texts[3] = {vs, gs, fs};
    const GLenum kinds[3] = {GL_VERTEX_SHADER, GL_GEOMETRY_SHADER, GL_FRAGMENT_SHADER};
    GLuint program = glCreateProgram();
    char log[4096] = "";
    for (int k = 0; k < 3; k++) {
        if (!texts[k]) continue;
        GLuint shader = glCreateShader(kinds[k]);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        GLint status = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        if (!status) { fprintf(stderr, "compile failed:\n%s\n%s\n", log, texts[k]); exit(1); }
        glAttachShader(program, shader);
    }
    if (count) glTransformFeedbackVaryings(program, count, names, mode);
    glLinkProgram(program);
    GLint status = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (status != links) { fprintf(stderr, "link %d, expected %d:\n%s\n", status, links, log); exit(1); }
    return program;
}

static const char *flat_fs = "#version 400 core\nuniform vec4 color; out vec4 c;\nvoid main() { c = color; }";
static const char *place_vs = "#version 400 core\nlayout(location = 0) in vec4 p;\nvoid main() { gl_Position = p; gl_PointSize = 1.0; }";

static GLuint buffer_of(const void *data, GLsizeiptr bytes) {
    GLuint b;
    glGenBuffers(1, &b);
    glBindBuffer(GL_ARRAY_BUFFER, b);
    glBufferData(GL_ARRAY_BUFFER, bytes, data, GL_DYNAMIC_COPY);
    return b;
}

static void contents(GLuint b, void *out, GLsizeiptr bytes) {
    glBindBuffer(GL_ARRAY_BUFFER, b);
    const void *at = glMapBufferRange(GL_ARRAY_BUFFER, 0, bytes, GL_MAP_READ_BIT);
    EXPECT(at);
    memcpy(out, at, bytes);
    glUnmapBuffer(GL_ARRAY_BUFFER);
    NO_ERROR();
}

static int lit(int x, int y) {
    uint8_t p[4];
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    return p[0] > 127 ? 1 : p[1] > 127 ? 2 : 0;
}

// Several buffers of a vertex shader's captures, components skipped in both.
static void skips(void) {
    static const char *const names[] = {"gl_SkipComponents1", "a", "gl_SkipComponents2", "gl_NextBuffer", "gl_NextBuffer", "b", "gl_SkipComponents4", "gl_Position"};
    const char *vs = "#version 400 core\nout vec2 a; out float b;\nvoid main() { a = vec2(gl_VertexID, 0.5); b = 10.0 + gl_VertexID; gl_Position = vec4(1, 2, 3, gl_VertexID); }";
    GLuint program = linked_program(vs, NULL, NULL, names, 8, GL_INTERLEAVED_ATTRIBS, 1);
    // The entries that capture nothing are listed, without a type.
    GLint count = 0;
    glGetProgramiv(program, GL_TRANSFORM_FEEDBACK_VARYINGS, &count);
    EXPECT(count == 8);
    char name[32];
    GLsizei size;
    GLenum type;
    glGetTransformFeedbackVarying(program, 2, sizeof name, NULL, &size, &type, name);
    EXPECT(size == 2 && type == GL_NONE && !strcmp(name, "gl_SkipComponents2"));
    glGetTransformFeedbackVarying(program, 3, sizeof name, NULL, &size, &type, name);
    EXPECT(size == 0 && type == GL_NONE && !strcmp(name, "gl_NextBuffer"));
    float fill[64];
    for (int i = 0; i < 64; i++) fill[i] = -7;
    GLuint first = buffer_of(fill, sizeof fill), third = buffer_of(fill, sizeof fill);
    glUseProgram(program);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, first);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 1, 0);
    glBeginTransformFeedback(GL_POINTS);
    ERROR_IS(GL_INVALID_OPERATION);                  // the third buffer is missing; the second takes nothing
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 2, third);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 2);
    glDrawArrays(GL_POINTS, 2, 1);
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    NO_ERROR();
    float got[32];
    contents(first, got, 80);
    for (int i = 0; i < 3; i++) {
        const float *v = got + 5 * i;
        EXPECT(v[0] == -7 && v[1] == i && v[2] == 0.5f && v[3] == -7 && v[4] == -7);
    }
    EXPECT(got[15] == -7);
    contents(third, got, 120);
    for (int i = 0; i < 3; i++) {
        const float *v = got + 9 * i;
        EXPECT(v[0] == 10 + i && v[1] == -7 && v[4] == -7 && v[5] == 1 && v[6] == 2 && v[7] == 3 && v[8] == i);
    }
    glTransformFeedbackVaryings(program, 1, names, GL_SEPARATE_ATTRIBS);
    ERROR_IS(GL_INVALID_OPERATION);
    static const char *const nexts[] = {"a", "gl_NextBuffer", "gl_NextBuffer", "gl_NextBuffer", "gl_NextBuffer"};
    glTransformFeedbackVaryings(program, 5, nexts, GL_INTERLEAVED_ATTRIBS);
    ERROR_IS(GL_INVALID_OPERATION);
    glDeleteProgram(program);
    glDeleteBuffers(1, &first);
    glDeleteBuffers(1, &third);
}

// Stream 0 a triangle over the left half a point, stream 1 two of them over the right, of `points` input points.
static const char *split_gs = "#version 400 core\nlayout(points) in; layout(points, max_vertices = 9) out;\n"
    "layout(stream = 0) out vec4 left; layout(stream = 1) out Right { vec4 right; float extra; };\n"
    "uniform int most;\n"
    "void main() {\n"
    "    if (gl_PrimitiveIDIn < most) for (int k = 0; k < 3; k++) { left = vec4(k == 1 ? 0.0 : -1.0, k == 2 ? 3.0 : -1.0, 0, 1); if (k == 1) left.y = -1.0;\n"
    "        gl_Position = vec4(2, 2, 2, 1); EmitVertex(); }\n"
    "    EndStreamPrimitive(1);\n"
    "    for (int k = 0; k < 6; k++) { right = vec4(k % 3 == 1 ? 1.0 : 0.0, k == 2 || k > 3 ? 1.0 : -1.0, 0, 1); if (k == 3) right = vec4(1, -1, 0, 1);\n"
    "        if (k == 4) right = vec4(1, 1, 0, 1); if (k == 5) right = vec4(0, 1, 0, 1); extra = k; EmitStreamVertex(1); }\n"
    "}";

static void streams(GLuint draw) {
    static const char *const names[] = {"left", "gl_NextBuffer", "right", "extra"};
    const char *vs = "#version 400 core\nvoid main() { gl_Position = vec4(0); }";
    GLuint program = linked_program(vs, split_gs, flat_fs, names, 4, GL_INTERLEAVED_ATTRIBS, 1);
    // One buffer takes one stream's.
    static const char *const mixed[] = {"left", "right"};
    linked_program(vs, split_gs, flat_fs, mixed, 2, GL_INTERLEAVED_ATTRIBS, 0);
    GLuint left = buffer_of(NULL, 4096), right = buffer_of(NULL, 4096), feedback, queries[4];
    glGenTransformFeedbacks(1, &feedback);
    glDrawTransformFeedback(GL_TRIANGLES, feedback);
    ERROR_IS(GL_INVALID_VALUE);                       // a name, no object yet
    glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, feedback);
    glDrawTransformFeedback(GL_TRIANGLES, feedback);
    ERROR_IS(GL_INVALID_OPERATION);                   // never ended
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, left);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 1, right);
    glGenQueries(4, queries);
    GLuint arrays[2];
    glGenVertexArrays(2, arrays);
    for (int k = 0; k < 2; k++) {
        glBindVertexArray(arrays[k]);
        glBindBuffer(GL_ARRAY_BUFFER, k ? right : left);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, k ? 20 : 16, NULL);
        glEnableVertexAttribArray(0);
    }
    for (int round = 0; round < 3; round++) {
        // Round 0 draws in the frame that captures; round 1 reads the captures first; round 2 captures nothing on stream 0.
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "most"), round == 2 ? 0 : 2);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_RASTERIZER_DISCARD);
        for (GLuint s = 0; s < 2; s++) {
            glBeginQueryIndexed(GL_PRIMITIVES_GENERATED, s, queries[s]);
            glBeginQueryIndexed(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, s, queries[2 + s]);
        }
        GLint current = 0;
        glGetQueryIndexediv(GL_PRIMITIVES_GENERATED, 1, GL_CURRENT_QUERY, &current);
        EXPECT(current == (GLint)queries[1]);
        NO_ERROR();
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 3);
        glEndTransformFeedback();
        for (GLuint s = 0; s < 2; s++) { glEndQueryIndexed(GL_PRIMITIVES_GENERATED, s); glEndQueryIndexed(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, s); }
        glDisable(GL_RASTERIZER_DISCARD);
        NO_ERROR();
        const GLuint wanted[4] = {round == 2 ? 0 : 6, 18, round == 2 ? 0 : 6, 18};
        if (round == 1) {
            for (int k = 0; k < 4; k++) { GLuint n = 99; glGetQueryObjectuiv(queries[k], GL_QUERY_RESULT, &n); EXPECT(n == wanted[k]); }
            float got[90];
            contents(right, got, sizeof got);
            for (int i = 0; i < 18; i++) EXPECT(got[5 * i + 3] == 1 && got[5 * i + 4] == i % 6);
        }
        glUseProgram(draw);
        glBindVertexArray(arrays[0]);
        glUniform4f(glGetUniformLocation(draw, "color"), 1, 0, 0, 1);
        glDrawTransformFeedback(GL_TRIANGLES, feedback);
        glBindVertexArray(arrays[1]);
        glUniform4f(glGetUniformLocation(draw, "color"), 0, 1, 0, 1);
        glDrawTransformFeedbackStream(GL_TRIANGLES, feedback, 1);
        NO_ERROR();
        EXPECT(lit(2, 2) == (round == 2 ? 0 : 1) && lit(SIZE - 3, 2) == 2 && lit(SIZE - 3, SIZE - 3) == 2 && lit(SIZE / 2 + 2, SIZE - 3) == 2);
        // Nothing captured on stream 2; a fan's indices need the count, which is waited for.
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawTransformFeedbackStream(GL_TRIANGLES, feedback, 2);
        EXPECT(lit(SIZE - 3, 2) == 0);
        glDrawTransformFeedbackStream(GL_TRIANGLE_FAN, feedback, 1);
        NO_ERROR();
        EXPECT(lit(SIZE - 3, 2) == 2);
        if (round != 1) for (int k = 0; k < 4; k++) { GLuint n = 99; glGetQueryObjectuiv(queries[k], GL_QUERY_RESULT, &n); EXPECT(n == wanted[k]); }
    }
    glDrawTransformFeedbackStream(GL_TRIANGLES, feedback, 4);
    ERROR_IS(GL_INVALID_VALUE);
    glBeginQueryIndexed(GL_ANY_SAMPLES_PASSED, 1, queries[0]);
    ERROR_IS(GL_INVALID_VALUE);
    glBeginQueryIndexed(GL_PRIMITIVES_GENERATED, 4, queries[0]);
    ERROR_IS(GL_INVALID_VALUE);
    glEndQueryIndexed(GL_PRIMITIVES_GENERATED, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, 0);
    glDeleteTransformFeedbacks(1, &feedback);
    glDeleteQueries(4, queries);
    glDeleteVertexArrays(2, arrays);
    glDeleteProgram(program);
}

// A vertex shader's captures, drawn from the frontend's count; and a buffer drawn from, then captured into, in one pass:
// the first draw takes what the buffer held.
static void in_order(GLuint draw) {
    static const char *const names[] = {"gl_Position"};
    GLuint move = linked_program("#version 400 core\nlayout(location = 0) in vec4 p;\nvoid main() { gl_Position = p + vec4(1, 0, 0, 0); }", NULL, flat_fs, names, 1,
        GL_INTERLEAVED_ATTRIBS, 1);
    static const float quad[24] = {-1, -1, 0, 1, 0, -1, 0, 1, -1, 1, 0, 1, 0, -1, 0, 1, 0, 1, 0, 1, -1, 1, 0, 1};
    GLuint from = buffer_of(quad, sizeof quad), to = buffer_of(quad, sizeof quad), array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glEnableVertexAttribArray(0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(draw);
    glUniform4f(glGetUniformLocation(draw, "color"), 1, 0, 0, 1);
    glBindBuffer(GL_ARRAY_BUFFER, to);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glUseProgram(move);
    glBindBuffer(GL_ARRAY_BUFFER, from);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, to);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    glUseProgram(draw);
    glUniform4f(glGetUniformLocation(draw, "color"), 0, 1, 0, 1);
    glBindBuffer(GL_ARRAY_BUFFER, to);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glDrawTransformFeedback(GL_TRIANGLES, 0);
    NO_ERROR();
    EXPECT(lit(4, SIZE / 2) == 1);
    EXPECT(lit(SIZE - 4, SIZE / 2) == 2);
    glDeleteProgram(move);
    glDeleteBuffers(1, &from);
    glDeleteBuffers(1, &to);
    glDeleteVertexArrays(1, &array);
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
#define LOAD(name) name = (name##_proc)eglGetProcAddress(#name); EXPECT(name)
    LOAD(glBeginQueryIndexed); LOAD(glEndQueryIndexed); LOAD(glGetQueryIndexediv); LOAD(glDrawTransformFeedback); LOAD(glDrawTransformFeedbackStream);
    GLint limit = 0;
    glGetIntegerv(0x8e71, &limit);                    // GL_MAX_VERTEX_STREAMS
    EXPECT(limit == 4);
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, SIZE, SIZE);
    GLuint draw = linked_program(place_vs, NULL, flat_fs, NULL, 0, 0, 1);
    skips();
    glBindVertexArray(array);
    in_order(draw);
    glBindVertexArray(array);
    streams(draw);
    eglTerminate(display);
    puts("gl_streams: ok");
    return 0;
}
