// Tezhip's program pipelines and glProgramUniform* in an ES 3.1 context. Separately linked programs whose
// stages name their uniforms, blocks, samplers and locations alike hold different values, which each pixel shows: a draw's
// color is worked out here from what each program was given. Then changed stages, relinks, a current program over the
// pipeline, transform feedback, compute, indirect draws, interfaces that do not match, and the errors.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected %s\n", __FILE__, __LINE__, e, #wanted); exit(1); } } while (0)

// ES 3.1's commands, found as an application finds them (unfinished: eglGetProcAddress gives them to harnesses alone).
#define COMMANDS(X) \
    X(PFNGLGENPROGRAMPIPELINESPROC, glGenProgramPipelines) X(PFNGLDELETEPROGRAMPIPELINESPROC, glDeleteProgramPipelines) \
    X(PFNGLISPROGRAMPIPELINEPROC, glIsProgramPipeline) X(PFNGLBINDPROGRAMPIPELINEPROC, glBindProgramPipeline) \
    X(PFNGLUSEPROGRAMSTAGESPROC, glUseProgramStages) X(PFNGLACTIVESHADERPROGRAMPROC, glActiveShaderProgram) \
    X(PFNGLCREATESHADERPROGRAMVPROC, glCreateShaderProgramv) X(PFNGLGETPROGRAMPIPELINEIVPROC, glGetProgramPipelineiv) \
    X(PFNGLGETPROGRAMPIPELINEINFOLOGPROC, glGetProgramPipelineInfoLog) X(PFNGLVALIDATEPROGRAMPIPELINEPROC, glValidateProgramPipeline) \
    X(PFNGLDISPATCHCOMPUTEPROC, glDispatchCompute) X(PFNGLMEMORYBARRIERPROC, glMemoryBarrier) X(PFNGLDRAWARRAYSINDIRECTPROC, glDrawArraysIndirect) \
    X(PFNGLPROGRAMUNIFORM1FPROC, glProgramUniform1f) X(PFNGLPROGRAMUNIFORM2FPROC, glProgramUniform2f) X(PFNGLPROGRAMUNIFORM3FPROC, glProgramUniform3f) \
    X(PFNGLPROGRAMUNIFORM4FPROC, glProgramUniform4f) X(PFNGLPROGRAMUNIFORM1IPROC, glProgramUniform1i) X(PFNGLPROGRAMUNIFORM2IPROC, glProgramUniform2i) \
    X(PFNGLPROGRAMUNIFORM3IPROC, glProgramUniform3i) X(PFNGLPROGRAMUNIFORM4IPROC, glProgramUniform4i) X(PFNGLPROGRAMUNIFORM1UIPROC, glProgramUniform1ui) \
    X(PFNGLPROGRAMUNIFORM2UIPROC, glProgramUniform2ui) X(PFNGLPROGRAMUNIFORM3UIPROC, glProgramUniform3ui) X(PFNGLPROGRAMUNIFORM4UIPROC, glProgramUniform4ui) \
    X(PFNGLPROGRAMUNIFORM1FVPROC, glProgramUniform1fv) X(PFNGLPROGRAMUNIFORM2FVPROC, glProgramUniform2fv) X(PFNGLPROGRAMUNIFORM3FVPROC, glProgramUniform3fv) \
    X(PFNGLPROGRAMUNIFORM4FVPROC, glProgramUniform4fv) X(PFNGLPROGRAMUNIFORM1IVPROC, glProgramUniform1iv) X(PFNGLPROGRAMUNIFORM2IVPROC, glProgramUniform2iv) \
    X(PFNGLPROGRAMUNIFORM3IVPROC, glProgramUniform3iv) X(PFNGLPROGRAMUNIFORM4IVPROC, glProgramUniform4iv) X(PFNGLPROGRAMUNIFORM1UIVPROC, glProgramUniform1uiv) \
    X(PFNGLPROGRAMUNIFORM2UIVPROC, glProgramUniform2uiv) X(PFNGLPROGRAMUNIFORM3UIVPROC, glProgramUniform3uiv) X(PFNGLPROGRAMUNIFORM4UIVPROC, glProgramUniform4uiv) \
    X(PFNGLPROGRAMUNIFORMMATRIX2FVPROC, glProgramUniformMatrix2fv) X(PFNGLPROGRAMUNIFORMMATRIX3FVPROC, glProgramUniformMatrix3fv) \
    X(PFNGLPROGRAMUNIFORMMATRIX4FVPROC, glProgramUniformMatrix4fv) X(PFNGLPROGRAMUNIFORMMATRIX2X3FVPROC, glProgramUniformMatrix2x3fv) \
    X(PFNGLPROGRAMUNIFORMMATRIX2X4FVPROC, glProgramUniformMatrix2x4fv) X(PFNGLPROGRAMUNIFORMMATRIX3X2FVPROC, glProgramUniformMatrix3x2fv) \
    X(PFNGLPROGRAMUNIFORMMATRIX3X4FVPROC, glProgramUniformMatrix3x4fv) X(PFNGLPROGRAMUNIFORMMATRIX4X2FVPROC, glProgramUniformMatrix4x2fv) \
    X(PFNGLPROGRAMUNIFORMMATRIX4X3FVPROC, glProgramUniformMatrix4x3fv)
#define DECLARE(type, name) static type p_##name;
COMMANDS(DECLARE)

enum { side = 16 };

static void show_log(GLuint program) {
    char log[4096];
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    fprintf(stderr, "link failed:\n%s\n", log);
    exit(1);
}

static GLuint single(GLenum stage, const char *text) {
    GLuint program = p_glCreateShaderProgramv(stage, 1, &text);
    GLint linked = 0, separable = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) show_log(program);
    glGetProgramiv(program, GL_PROGRAM_SEPARABLE, &separable);
    EXPECT(separable);
    NO_ERROR();
    return program;
}

static GLuint whole(const char *vertex, const char *fragment, int separable) {
    GLuint program = glCreateProgram();
    const char *texts[2] = {vertex, fragment};
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glProgramParameteri(program, GL_PROGRAM_SEPARABLE, separable);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) show_log(program);
    NO_ERROR();
    return program;
}

static void clear_and_draw(void) { glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_TRIANGLES, 0, 3); }
static void color_is(int line, int r, int g, int b, int a) {
    uint8_t pixels[side * side * 4];
    int wanted[4] = {r, g, b, a};
    glReadPixels(0, 0, side, side, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    for (int i = 0; i < side * side; i++) {
        for (int k = 0; k < 4; k++) {
            if (abs(pixels[4 * i + k] - wanted[k]) > 1) {
                fprintf(stderr, "line %d: pixel %d is %d %d %d %d, expected %d %d %d %d\n", line, i, pixels[4 * i], pixels[4 * i + 1], pixels[4 * i + 2],
                    pixels[4 * i + 3], r, g, b, a);
                exit(1);
            }
        }
    }
}
#define DRAWS(r, g, b, a) do { clear_and_draw(); color_is(__LINE__, r, g, b, a); } while (0)

static int valid(GLuint pipeline) {
    GLint status = -1, length = -1;
    p_glValidateProgramPipeline(pipeline);
    p_glGetProgramPipelineiv(pipeline, GL_VALIDATE_STATUS, &status);
    p_glGetProgramPipelineiv(pipeline, GL_INFO_LOG_LENGTH, &length);
    char log[2048] = "";
    GLsizei written = -1;
    p_glGetProgramPipelineInfoLog(pipeline, sizeof log, &written, log);
    NO_ERROR();
    EXPECT(written == (length ? length - 1 : 0) && (status || length > 0));
    return status;
}

// A triangle over everything. `tint`, `Values`, `image` and location 1 are the fragment programs' names too.
static const char *vertex_text =
    "#version 310 es\n"
    "layout(location = 1) uniform vec4 tint;\n"
    "uniform float steps[3];\n"
    "layout(std140) uniform Values { vec4 first; vec4 second; } values;\n"
    "uniform mediump sampler2D image;\n"
    "out highp vec4 mark;\n"
    "void main() {\n"
    "    gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0);\n"
    "    mark = vec4(tint.x + steps[2], values.second.x, textureLod(image, vec2(0.5), 0.0).x, 1.0);\n"
    "}\n";
// r: the vertex program's tint.x + steps[2]; g: its block's plus this one's; b: its texture's plus this one's; a: this tint.
static const char *mixing =
    "#version 310 es\n"
    "layout(location = 1) uniform highp float tint;\n"
    "uniform highp float steps[2];\n"
    "layout(std140) uniform Values { highp float first; highp float second; };\n"
    "uniform mediump sampler2D image;\n"
    "in highp vec4 mark;\n"
    "out highp vec4 color;\n"
    "void main() { color = vec4(mark.x + steps[1], mark.y + second, mark.z + texture(image, vec2(0.5)).y, tint + first); }\n";
static const char *flooding =
    "#version 310 es\nuniform highp vec4 tint;\nin highp vec4 mark;\nout highp vec4 color;\nvoid main() { color = tint + 0.0 * mark; }\n";
static const char *plain_vertex =
    "#version 310 es\nvoid main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); }\n";
static const char *plain_fragment = "#version 310 es\nuniform highp vec4 tint;\nout highp vec4 color;\nvoid main() { color = tint; }\n";

static GLuint texel(int red, int green) {
    GLuint texture = 0;
    uint8_t bytes[4] = {(uint8_t)red, (uint8_t)green, 0, 255};
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return texture;
}

static GLuint uniform_buffer(GLsizeiptr bytes, const void *data) {
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_UNIFORM_BUFFER, buffer);
    glBufferData(GL_UNIFORM_BUFFER, bytes, data, GL_STATIC_DRAW);
    return buffer;
}

static GLint at(GLuint program, const char *name) { GLint l = glGetUniformLocation(program, name); EXPECT(l >= 0); return l; }

// Every glProgramUniform* form, read back.
static void forms(void) {
    static const char *text =
        "#version 310 es\nprecision highp float;\nprecision highp int;\n"
        "uniform float f1; uniform vec2 f2; uniform vec3 f3[2]; uniform vec4 f4;\n"
        "uniform int i1; uniform ivec2 i2; uniform ivec3 i3; uniform ivec4 i4[2];\n"
        "uniform uint u1; uniform uvec2 u2[2]; uniform uvec3 u3; uniform uvec4 u4;\n"
        "uniform mat2 m22; uniform mat3 m33; uniform mat4 m44; uniform mat2x3 m23; uniform mat2x4 m24; uniform mat3x2 m32;\n"
        "uniform mat3x4 m34; uniform mat4x2 m42; uniform mat4x3 m43;\n"
        "out vec4 color;\n"
        "void main() {\n"
        "    float a = f1 + f2.x + f3[0].x + f3[1].x + f4.x + float(i1 + i2.x + i3.x + i4[0].x + i4[1].x) + float(u1 + u2[0].x + u2[1].x + u3.x + u4.x);\n"
        "    float b = m22[0].x + m33[0].x + m44[0].x + m23[0].x + m24[0].x + m32[0].x + m34[0].x + m42[0].x + m43[0].x;\n"
        "    color = vec4(a, b, 0.0, 1.0);\n"
        "}\n";
    GLuint p = single(GL_FRAGMENT_SHADER, text);
    GLfloat f[16], got[16];
    GLint i[4] = {-1, 2, -3, 4}, igot[4];
    GLuint u[4] = {5, 0xfffffff0u, 7, 8}, ugot[4];
    for (int k = 0; k < 16; k++) f[k] = (float)k * 1.5f - 3;
#define FLOATS(name, n) do { glGetUniformfv(p, at(p, name), got); EXPECT(memcmp(got, f, (n) * 4) == 0); } while (0)
#define INTS(name, n) do { glGetUniformiv(p, at(p, name), igot); EXPECT(memcmp(igot, i, (n) * 4) == 0); } while (0)
#define UINTS(name, n) do { glGetUniformuiv(p, at(p, name), ugot); EXPECT(memcmp(ugot, u, (n) * 4) == 0); } while (0)
    p_glProgramUniform1f(p, at(p, "f1"), f[0]); FLOATS("f1", 1);
    p_glProgramUniform2f(p, at(p, "f2"), f[0], f[1]); FLOATS("f2", 2);
    p_glProgramUniform3f(p, at(p, "f3[1]"), f[0], f[1], f[2]); FLOATS("f3[1]", 3);
    p_glProgramUniform4f(p, at(p, "f4"), f[0], f[1], f[2], f[3]); FLOATS("f4", 4);
    p_glProgramUniform1i(p, at(p, "i1"), i[0]); INTS("i1", 1);
    p_glProgramUniform2i(p, at(p, "i2"), i[0], i[1]); INTS("i2", 2);
    p_glProgramUniform3i(p, at(p, "i3"), i[0], i[1], i[2]); INTS("i3", 3);
    p_glProgramUniform4i(p, at(p, "i4[1]"), i[0], i[1], i[2], i[3]); INTS("i4[1]", 4);
    p_glProgramUniform1ui(p, at(p, "u1"), u[0]); UINTS("u1", 1);
    p_glProgramUniform2ui(p, at(p, "u2[1]"), u[0], u[1]); UINTS("u2[1]", 2);
    p_glProgramUniform3ui(p, at(p, "u3"), u[0], u[1], u[2]); UINTS("u3", 3);
    p_glProgramUniform4ui(p, at(p, "u4"), u[0], u[1], u[2], u[3]); UINTS("u4", 4);
    NO_ERROR();
    for (int k = 0; k < 16; k++) f[k] = 100 - (float)k;
    for (int k = 0; k < 4; k++) { i[k] = 40 - k; u[k] = 60u + (GLuint)k; }
    p_glProgramUniform1fv(p, at(p, "f1"), 1, f); FLOATS("f1", 1);
    p_glProgramUniform2fv(p, at(p, "f2"), 1, f); FLOATS("f2", 2);
    p_glProgramUniform3fv(p, at(p, "f3"), 1, f); FLOATS("f3", 3);
    p_glProgramUniform4fv(p, at(p, "f4"), 1, f); FLOATS("f4", 4);
    p_glProgramUniform1iv(p, at(p, "i1"), 1, i); INTS("i1", 1);
    p_glProgramUniform2iv(p, at(p, "i2"), 1, i); INTS("i2", 2);
    p_glProgramUniform3iv(p, at(p, "i3"), 1, i); INTS("i3", 3);
    p_glProgramUniform4iv(p, at(p, "i4"), 1, i); INTS("i4", 4);
    p_glProgramUniform1uiv(p, at(p, "u1"), 1, u); UINTS("u1", 1);
    p_glProgramUniform2uiv(p, at(p, "u2"), 1, u); UINTS("u2", 2);
    p_glProgramUniform3uiv(p, at(p, "u3"), 1, u); UINTS("u3", 3);
    p_glProgramUniform4uiv(p, at(p, "u4"), 1, u); UINTS("u4", 4);
    p_glProgramUniformMatrix2fv(p, at(p, "m22"), 1, GL_FALSE, f); FLOATS("m22", 4);
    p_glProgramUniformMatrix3fv(p, at(p, "m33"), 1, GL_FALSE, f); FLOATS("m33", 9);
    p_glProgramUniformMatrix4fv(p, at(p, "m44"), 1, GL_FALSE, f); FLOATS("m44", 16);
    p_glProgramUniformMatrix2x3fv(p, at(p, "m23"), 1, GL_FALSE, f); FLOATS("m23", 6);
    p_glProgramUniformMatrix2x4fv(p, at(p, "m24"), 1, GL_FALSE, f); FLOATS("m24", 8);
    p_glProgramUniformMatrix3x2fv(p, at(p, "m32"), 1, GL_FALSE, f); FLOATS("m32", 6);
    p_glProgramUniformMatrix3x4fv(p, at(p, "m34"), 1, GL_FALSE, f); FLOATS("m34", 12);
    p_glProgramUniformMatrix4x2fv(p, at(p, "m42"), 1, GL_FALSE, f); FLOATS("m42", 8);
    p_glProgramUniformMatrix4x3fv(p, at(p, "m43"), 1, GL_FALSE, f); FLOATS("m43", 12);
    NO_ERROR();
    p_glProgramUniformMatrix2x3fv(p, at(p, "m23"), 1, GL_TRUE, f);
    glGetUniformfv(p, at(p, "m23"), got);
    for (int column = 0; column < 2; column++) for (int row = 0; row < 3; row++) EXPECT(got[3 * column + row] == f[2 * row + column]);
    p_glProgramUniform1f(p, -1, 1);
    NO_ERROR();
    p_glProgramUniform1i(p, at(p, "f1"), 1); ERROR_IS(GL_INVALID_OPERATION);
    p_glProgramUniform1f(p, 9999, 1); ERROR_IS(GL_INVALID_OPERATION);
    p_glProgramUniform1fv(p, at(p, "f1"), -1, f); ERROR_IS(GL_INVALID_VALUE);
    p_glProgramUniform1f(99999, 0, 1); ERROR_IS(GL_INVALID_VALUE);
    GLuint empty = glCreateProgram();
    p_glProgramUniform1f(empty, 0, 1); ERROR_IS(GL_INVALID_OPERATION);
    glDeleteProgram(empty);
    glDeleteProgram(p);
    NO_ERROR();
}

static int matches(const char *output, const char *write, const char *input) {
    char vertex[512], fragment[512];
    snprintf(vertex, sizeof vertex, "#version 310 es\n%s\nvoid main() { gl_Position = vec4(0); %s }\n", output, write);
    snprintf(fragment, sizeof fragment, "#version 310 es\nprecision highp float;\n%s\nout vec4 color;\nvoid main() { color = vec4(1); }\n", input);
    GLuint v = single(GL_VERTEX_SHADER, vertex), f = single(GL_FRAGMENT_SHADER, fragment), o = 0;
    p_glGenProgramPipelines(1, &o);
    p_glUseProgramStages(o, GL_VERTEX_SHADER_BIT, v);
    p_glUseProgramStages(o, GL_FRAGMENT_SHADER_BIT, f);
    int status = valid(o);
    p_glBindProgramPipeline(o);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (status) NO_ERROR(); else ERROR_IS(GL_INVALID_OPERATION);
    p_glDeleteProgramPipelines(1, &o);
    glDeleteProgram(v);
    glDeleteProgram(f);
    NO_ERROR();
    return status;
}

int main(void) {
    const char *target = getenv("TEZHIP_GL_TARGET");
    int metal = !(target && strcmp(target, "vulkan") == 0);
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    EGLint wanted_config[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted_config, &config, 1, &found) && found == 1);
    EGLint context_attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
    EGLint surface_attributes[] = {EGL_WIDTH, side, EGL_HEIGHT, side, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surface_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
#define FIND(type, name) p_##name = (type)eglGetProcAddress(#name); EXPECT(p_##name);
    COMMANDS(FIND)
    glClearColor(0, 0, 0, 0);
    forms();

    // Two programs that name everything alike.
    GLuint v = single(GL_VERTEX_SHADER, vertex_text), f = single(GL_FRAGMENT_SHADER, mixing), flood = single(GL_FRAGMENT_SHADER, flooding);
    const float vertex_values[8] = {0, 0, 0, 0, 0.2f, 0, 0, 0}, fragment_values[4] = {0.4f, 0.1f, 0, 0};
    glBindBufferBase(GL_UNIFORM_BUFFER, 3, uniform_buffer(sizeof vertex_values, vertex_values));
    glBindBufferBase(GL_UNIFORM_BUFFER, 5, uniform_buffer(sizeof fragment_values, fragment_values));
    glUniformBlockBinding(v, glGetUniformBlockIndex(v, "Values"), 3);
    glUniformBlockBinding(f, glGetUniformBlockIndex(f, "Values"), 5);
    glActiveTexture(GL_TEXTURE2);
    texel(51, 255);
    glActiveTexture(GL_TEXTURE4);
    texel(255, 102);
    p_glProgramUniform1i(v, at(v, "image"), 2);
    p_glProgramUniform1i(f, at(f, "image"), 4);
    EXPECT(at(v, "tint") == 1 && at(f, "tint") == 1);
    p_glProgramUniform4f(v, 1, 0.1f, 9, 9, 9);
    p_glProgramUniform1f(f, 1, 0.2f);
    p_glProgramUniform1f(v, at(v, "steps[2]"), 0.2f);
    p_glProgramUniform1f(f, at(f, "steps[1]"), 0.4f);
    p_glProgramUniform4f(flood, at(flood, "tint"), 0, 0.4f, 0.8f, 1);
    GLuint o[3] = {0};
    p_glGenProgramPipelines(3, o);
    EXPECT(!p_glIsProgramPipeline(o[0]));
    p_glBindProgramPipeline(o[0]);
    EXPECT(p_glIsProgramPipeline(o[0]));
    EXPECT(!valid(o[0]));
    p_glUseProgramStages(o[0], GL_VERTEX_SHADER_BIT, v);
    p_glUseProgramStages(o[0], GL_FRAGMENT_SHADER_BIT, f);
    EXPECT(valid(o[0]));
    GLint value = -1;
    glGetIntegerv(GL_PROGRAM_PIPELINE_BINDING, &value);
    EXPECT(value == (GLint)o[0]);
    p_glGetProgramPipelineiv(o[0], GL_FRAGMENT_SHADER, &value);
    EXPECT(value == (GLint)f);
    // r .1 + .2 + .4, g .2 + .1, b .2 + .4, a .2 + .4.
    DRAWS(178, 77, 153, 153);
    glGetIntegerv(GL_CURRENT_PROGRAM, &value);
    EXPECT(value == 0);
    // One program's values change, by glProgramUniform* and as the active program.
    p_glProgramUniform4f(v, 1, 0.3f, 0, 0, 0);
    DRAWS(230, 77, 153, 153);
    glUniform1f(1, 0.6f);
    ERROR_IS(GL_INVALID_OPERATION);
    p_glActiveShaderProgram(o[0], f);
    glUniform1f(1, 0.6f);
    DRAWS(230, 77, 153, 255);
    p_glActiveShaderProgram(o[0], v);
    glUniform4f(1, 0, 0, 0, 0);
    DRAWS(153, 77, 153, 255);
    p_glProgramUniform1i(f, at(f, "image"), 2);
    glUniformBlockBinding(f, glGetUniformBlockIndex(f, "Values"), 3);
    p_glProgramUniform1f(f, 1, 0.2f);
    DRAWS(153, 51, 255, 51);
    p_glProgramUniform1i(f, at(f, "image"), 4);
    glUniformBlockBinding(f, glGetUniformBlockIndex(f, "Values"), 5);

    // Another fragment program and back; a second pipeline of the same programs; none.
    p_glUseProgramStages(o[0], GL_FRAGMENT_SHADER_BIT, flood);
    DRAWS(0, 102, 204, 255);
    p_glUseProgramStages(o[0], GL_FRAGMENT_SHADER_BIT, f);
    DRAWS(153, 77, 153, 153);
    p_glUseProgramStages(o[1], GL_VERTEX_SHADER_BIT | GL_FRAGMENT_SHADER_BIT, v);
    p_glGetProgramPipelineiv(o[1], GL_FRAGMENT_SHADER, &value);
    EXPECT(value == 0);
    p_glUseProgramStages(o[1], GL_FRAGMENT_SHADER_BIT, f);
    p_glBindProgramPipeline(o[1]);
    p_glProgramUniform4f(v, 1, 0.1f, 0, 0, 0);
    DRAWS(178, 77, 153, 153);
    p_glBindProgramPipeline(o[0]);
    DRAWS(178, 77, 153, 153);
    p_glBindProgramPipeline(0);
    DRAWS(0, 0, 0, 0);
    p_glBindProgramPipeline(o[2]);
    DRAWS(0, 0, 0, 0);
    p_glUseProgramStages(o[2], GL_FRAGMENT_SHADER_BIT, f);
    DRAWS(0, 0, 0, 0);

    // A current program draws, whatever pipeline is bound; a whole separable program in a pipeline; one stage of it is refused.
    GLuint both = whole(plain_vertex, plain_fragment, 1);
    glUseProgram(both);
    glUniform4f(at(both, "tint"), 1, 0, 0, 1);
    p_glBindProgramPipeline(o[0]);
    DRAWS(255, 0, 0, 255);
    glUseProgram(0);
    DRAWS(178, 77, 153, 153);
    p_glUseProgramStages(o[2], GL_ALL_SHADER_BITS, both);
    p_glBindProgramPipeline(o[2]);
    EXPECT(valid(o[2]));
    DRAWS(255, 0, 0, 255);
    p_glProgramUniform4f(both, at(both, "tint"), 0, 1, 0, 1);
    DRAWS(0, 255, 0, 255);
    p_glUseProgramStages(o[2], GL_FRAGMENT_SHADER_BIT, 0);
    EXPECT(!valid(o[2]));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ERROR_IS(GL_INVALID_OPERATION);
    p_glUseProgramStages(o[2], GL_ALL_SHADER_BITS, both);
    glProgramParameteri(both, GL_PROGRAM_SEPARABLE, GL_FALSE);
    glGetProgramiv(both, GL_PROGRAM_SEPARABLE, &value);
    EXPECT(value == 1);
    glLinkProgram(both);
    EXPECT(!valid(o[2]));
    p_glUseProgramStages(o[2], GL_ALL_SHADER_BITS, both);
    ERROR_IS(GL_INVALID_OPERATION);

    // A relink takes effect in the bound pipeline; one that fails leaves what was there; a deleted program goes on drawing.
    GLuint again = glCreateProgram(), shader = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(shader, 1, &flooding, NULL);
    glCompileShader(shader);
    glAttachShader(again, shader);
    glProgramParameteri(again, GL_PROGRAM_SEPARABLE, GL_TRUE);
    glLinkProgram(again);
    p_glProgramUniform4f(again, at(again, "tint"), 0, 0, 1, 1);
    p_glUseProgramStages(o[1], GL_FRAGMENT_SHADER_BIT, again);
    p_glBindProgramPipeline(o[1]);
    DRAWS(0, 0, 255, 255);
    static const char *yellow = "#version 310 es\nin highp vec4 mark;\nout highp vec4 color;\nvoid main() { color = vec4(1, 1, 0, 1) + 0.0 * mark; }\n";
    glShaderSource(shader, 1, &yellow, NULL);
    glCompileShader(shader);
    glLinkProgram(again);
    DRAWS(255, 255, 0, 255);
    static const char *broken = "#version 310 es\nvoid main() { nothing(); }\n";
    glShaderSource(shader, 1, &broken, NULL);
    glCompileShader(shader);
    glLinkProgram(again);
    glGetProgramiv(again, GL_LINK_STATUS, &value);
    EXPECT(value == 0);
    DRAWS(255, 255, 0, 255);
    glDeleteProgram(again);
    DRAWS(255, 255, 0, 255);

    // An indirect draw, after a direct one of another pipeline.
    const GLuint parameters[4] = {3, 1, 0, 0};
    GLuint arguments = 0, array = 0;
    glGenBuffers(1, &arguments);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, arguments);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof parameters, parameters, GL_STATIC_DRAW);
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    p_glBindProgramPipeline(o[0]);
    glClear(GL_COLOR_BUFFER_BIT);
    p_glDrawArraysIndirect(GL_TRIANGLES, NULL);
    color_is(__LINE__, 178, 77, 153, 153);
    glBindVertexArray(0);

    // Compute, whose program and the draws' stand in one pipeline; storage named alike in each stage.
    static const char *writing =
        "#version 310 es\nlayout(local_size_x = 1) in;\nuniform uint tint;\nlayout(std430, binding = 0) buffer Data { uint data[]; };\n"
        "void main() { data[0] = tint; }\n";
    static const char *storing_vertex =
        "#version 310 es\nlayout(std430, binding = 0) readonly buffer Data { uint data[]; };\nflat out highp uint mark;\n"
        "void main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); mark = data[0]; }\n";
    static const char *storing_fragment =
        "#version 310 es\nlayout(std430, binding = 1) readonly buffer Data { highp vec4 data; };\nflat in highp uint mark;\nout highp vec4 color;\n"
        "void main() { color = vec4(float(mark) / 255.0, data.yzw); }\n";
    const float stored[4] = {9, 0.4f, 0.6f, 0.8f};
    GLuint storage[2], reader = single(GL_VERTEX_SHADER, storing_vertex), painter = single(GL_FRAGMENT_SHADER, storing_fragment);
    GLuint kernel = single(GL_COMPUTE_SHADER, writing);
    glGenBuffers(2, storage);
    for (int k = 0; k < 2; k++) {
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, (GLuint)k, storage[k]);
        glBufferData(GL_SHADER_STORAGE_BUFFER, 16, k ? stored : NULL, GL_STATIC_DRAW);
    }
    p_glUseProgramStages(o[1], GL_ALL_SHADER_BITS, 0);
    p_glUseProgramStages(o[1], GL_VERTEX_SHADER_BIT, reader);
    p_glUseProgramStages(o[1], GL_FRAGMENT_SHADER_BIT, painter);
    p_glBindProgramPipeline(o[1]);
    p_glDispatchCompute(1, 1, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    p_glUseProgramStages(o[1], GL_COMPUTE_SHADER_BIT, kernel);
    p_glProgramUniform1ui(kernel, at(kernel, "tint"), 200);
    EXPECT(valid(o[1]));
    p_glDispatchCompute(1, 1, 1);
    p_glMemoryBarrier(GL_ALL_BARRIER_BITS);
    DRAWS(200, 102, 153, 204);

    // Transform feedback from a pipeline of a vertex program alone, then of a pair; stages changed while it captures.
    static const char *counting = "#version 310 es\nuniform highp float tint;\nout highp float mark;\nvoid main() { gl_Position = vec4(0); mark = tint + float(gl_VertexID); }\n";
    static const char *fading = "#version 310 es\nuniform highp vec4 tint;\nin highp float mark;\nout highp vec4 color;\nvoid main() { color = tint * mark; }\n";
    GLuint counter = glCreateProgram(), fade = single(GL_FRAGMENT_SHADER, fading), captured = 0;
    shader = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(shader, 1, &counting, NULL);
    glCompileShader(shader);
    glAttachShader(counter, shader);
    glProgramParameteri(counter, GL_PROGRAM_SEPARABLE, GL_TRUE);
    const char *varying = "mark";
    glTransformFeedbackVaryings(counter, 1, &varying, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(counter);
    glGenBuffers(1, &captured);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, captured);
    p_glUseProgramStages(o[1], GL_ALL_SHADER_BITS, 0);
    p_glUseProgramStages(o[1], GL_VERTEX_SHADER_BIT, counter);
    for (int pass = 0; pass < 2; pass++) {
        if (pass) p_glUseProgramStages(o[1], GL_FRAGMENT_SHADER_BIT, fade);
        p_glProgramUniform1f(counter, at(counter, "tint"), 10.0f * (float)(pass + 1));
        glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 24, NULL, GL_DYNAMIC_READ);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 3);
        NO_ERROR();
        p_glBindProgramPipeline(o[0]);
        ERROR_IS(GL_INVALID_OPERATION);
        glLinkProgram(counter);
        ERROR_IS(GL_INVALID_OPERATION);
        glEndTransformFeedback();
        const float *marks = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 12, GL_MAP_READ_BIT);
        // (Host Vulkan captures nothing, a recorded deviation.)
        EXPECT(marks);
        for (int k = 0; k < 3 && metal; k++) EXPECT(marks[k] == 10.0f * (float)(pass + 1) + (float)k);
        glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
        NO_ERROR();
    }

    // ES 3.1's interfaces between programs match exactly.
    EXPECT(matches("", "", ""));
    EXPECT(matches("out highp vec2 a; flat out highp int b;", "a = vec2(0); b = 0;", "flat in highp int b; in vec2 a;"));
    EXPECT(matches("layout(location = 2) out highp vec2 a;", "a = vec2(0);", "layout(location = 2) in vec2 other;"));
    EXPECT(matches("struct S { highp vec2 a; }; out S s;", "s.a = vec2(0);", "struct S { highp vec2 a; }; in S s;"));
    EXPECT(!matches("out highp vec2 a;", "a = vec2(0);", ""));
    EXPECT(!matches("", "", "in vec2 a;"));
    EXPECT(!matches("out highp vec2 a;", "a = vec2(0);", "in vec3 a;"));
    EXPECT(!matches("out highp vec2 a;", "a = vec2(0);", "in mediump vec2 a;"));
    EXPECT(!matches("out highp vec2 a;", "a = vec2(0);", "flat in vec2 a;"));
    EXPECT(!matches("layout(location = 2) out highp vec2 a;", "a = vec2(0);", "layout(location = 1) in vec2 a;"));
    EXPECT(!matches("layout(location = 0) out highp vec2 a;", "a = vec2(0);", "in vec2 a;"));
    EXPECT(!matches("out highp vec2 a;", "a = vec2(0);", "layout(location = 0) in vec2 a;"));
    EXPECT(!matches("struct S { highp vec2 a; }; out S s;", "s.a = vec2(0);", "struct T { highp vec2 a; }; in T s;"));
    EXPECT(!matches("struct S { highp vec2 a; }; out S s;", "s.a = vec2(0);", "struct S { mediump vec2 a; }; in S s;"));

    p_glBindProgramPipeline(o[0]);
    p_glUseProgramStages(o[0], 0x40000000, v); ERROR_IS(GL_INVALID_VALUE);
    p_glUseProgramStages(o[0], GL_VERTEX_SHADER_BIT, 99999); ERROR_IS(GL_INVALID_VALUE);
    p_glUseProgramStages(99999, GL_VERTEX_SHADER_BIT, v); ERROR_IS(GL_INVALID_OPERATION);
    p_glActiveShaderProgram(99999, v); ERROR_IS(GL_INVALID_OPERATION);
    p_glBindProgramPipeline(99999); ERROR_IS(GL_INVALID_OPERATION);
    p_glGetProgramPipelineiv(o[0], GL_LINK_STATUS, &value); ERROR_IS(GL_INVALID_ENUM);
    p_glValidateProgramPipeline(99999); ERROR_IS(GL_INVALID_OPERATION);
    p_glGetProgramPipelineInfoLog(99999, 0, NULL, NULL); ERROR_IS(GL_INVALID_VALUE);
    p_glGenProgramPipelines(-1, o); ERROR_IS(GL_INVALID_VALUE);
    EXPECT(p_glCreateShaderProgramv(GL_TEXTURE_2D, 1, &plain_vertex) == 0); ERROR_IS(GL_INVALID_ENUM);
    EXPECT(p_glCreateShaderProgramv(GL_VERTEX_SHADER, -1, &plain_vertex) == 0); ERROR_IS(GL_INVALID_VALUE);
    glProgramParameteri(v, GL_PROGRAM_SEPARABLE, 501); ERROR_IS(GL_INVALID_VALUE);
    GLuint failed = p_glCreateShaderProgramv(GL_FRAGMENT_SHADER, 1, &broken);
    glGetProgramiv(failed, GL_LINK_STATUS, &value);
    EXPECT(failed && value == 0);
    glGetProgramiv(failed, GL_INFO_LOG_LENGTH, &value);
    EXPECT(value > 1);
    // Deleted while bound, and its programs before it.
    glDeleteProgram(v);
    glDeleteProgram(f);
    DRAWS(178, 77, 153, 153);
    p_glDeleteProgramPipelines(3, o);
    glGetIntegerv(GL_PROGRAM_PIPELINE_BINDING, &value);
    EXPECT(value == 0 && !p_glIsProgramPipeline(o[0]));
    DRAWS(0, 0, 0, 0);
    EXPECT(!glIsProgram(v));
    NO_ERROR();
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    EXPECT(eglDestroyContext(display, context) && eglTerminate(display));
    puts("pipelines: passed");
    return 0;
}
