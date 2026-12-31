// Tezhip's ES 3.1 vertex attribute bindings: random attribute formats, relative offsets, binding points,
// buffers, offsets, strides (0 included) and divisors, set by the new commands and by glVertexAttribPointer and
// glVertexAttribDivisor mixed among them on several vertex array objects, against a model of GL ES 3.1's 10.3 kept here: every
// value each vertex of each instance reads, by glDrawArrays (from a first vertex) and glDrawElements, and every query. Then
// deleted buffers, the errors, and ES 3.0's refusals.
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

#define COMMANDS(X) \
    X(PFNGLBINDVERTEXBUFFERPROC, glBindVertexBuffer) X(PFNGLVERTEXATTRIBFORMATPROC, glVertexAttribFormat) \
    X(PFNGLVERTEXATTRIBIFORMATPROC, glVertexAttribIFormat) X(PFNGLVERTEXATTRIBBINDINGPROC, glVertexAttribBinding) \
    X(PFNGLVERTEXBINDINGDIVISORPROC, glVertexBindingDivisor)
#define DECLARE(type, name) static type p_##name;
COMMANDS(DECLARE)

#define VERTICES 8
#define INSTANCES 5
#define BYTES 4096
#define ARRAYS 3
#define USED 3          // attributes the program reads
#define POINTS 5        // binding points the random states use (16 exist)

static uint32_t seed = 12345;
static uint32_t pick(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }

// The model: an attribute's format and binding point, and a binding point's buffer.
typedef struct { GLint size; GLenum type; int normalized, integer; GLuint relative, point; GLint stride; intptr_t pointer; } Attrib;
typedef struct { int buffer; intptr_t offset; GLsizei stride; GLuint divisor; } Point;
typedef struct { Attrib attribs[16]; Point points[16]; } Model;

static GLuint buffers[3];
static uint8_t data[3][BYTES];

static void fresh(Model *m) {
    for (int k = 0; k < 16; k++) {
        m->attribs[k] = (Attrib){4, GL_FLOAT, 0, 0, 0, (GLuint)k, 0, 0};
        m->points[k] = (Point){-1, 0, 16, 0};
    }
}

static int type_size(GLenum t) { return t == GL_UNSIGNED_BYTE || t == GL_BYTE ? 1 : t == GL_UNSIGNED_SHORT || t == GL_SHORT ? 2 : 4; }

// Attribute 0 is a uvec2 (unsigned types as integers), 1 an ivec2 (signed ones), 2 a vec4 of normalized unsigned bytes.
static void random_format(int k, GLint *size, GLenum *type) {
    static const GLenum unsigneds[3] = {GL_UNSIGNED_INT, GL_UNSIGNED_SHORT, GL_UNSIGNED_BYTE}, signeds[3] = {GL_INT, GL_SHORT, GL_BYTE};
    *type = k == 2 ? GL_UNSIGNED_BYTE : (k == 0 ? unsigneds : signeds)[pick(3)];
    *size = k == 2 ? 4 : 1 + (GLint)pick(2);
}

static uint32_t fetch(const Model *m, int k, int component, int vertex, int instance) {
    const Attrib *a = &m->attribs[k];
    const Point *p = &m->points[a->point];
    if (component >= a->size) return component == 3 ? 1 : 0;
    long element = p->divisor ? instance / (long)p->divisor : vertex;
    const uint8_t *at = data[p->buffer] + p->offset + a->relative + element * p->stride + component * type_size(a->type);
    switch (a->type) {
        case GL_UNSIGNED_BYTE: return at[0];
        case GL_BYTE: return (uint32_t)(int32_t)(int8_t)at[0];
        case GL_UNSIGNED_SHORT: { uint16_t v; memcpy(&v, at, 2); return v; }
        case GL_SHORT: { int16_t v; memcpy(&v, at, 2); return (uint32_t)(int32_t)v; }
        default: { uint32_t v; memcpy(&v, at, 4); return v; }
    }
}

static const GLushort indices[VERTICES] = {3, 7, 4, 6, 5, 3, 9, 4};

// Draws and checks the current object: vertex n lands on column n's texel, instance on its row.
static void draw_and_check(const Model *m, int step, GLint base) {
    static uint32_t got[2][VERTICES * INSTANCES][4];
    for (int indexed = 0; indexed < 2; indexed++) {
        const GLuint clear[4] = {0xdeadbeef, 0xdeadbeef, 0xdeadbeef, 0xdeadbeef};
        for (int k = 0; k < 2; k++) glClearBufferuiv(GL_COLOR, k, clear);
        glUniform1i(base, indexed ? 3 : 2);
        if (indexed) glDrawElementsInstanced(GL_POINTS, VERTICES, GL_UNSIGNED_SHORT, NULL, INSTANCES);
        else glDrawArraysInstanced(GL_POINTS, 2, VERTICES, INSTANCES);
        for (int k = 0; k < 2; k++) {
            glReadBuffer(GL_COLOR_ATTACHMENT0 + (GLenum)k);
            glReadPixels(0, 0, VERTICES, INSTANCES, GL_RGBA_INTEGER, GL_UNSIGNED_INT, got[k]);
        }
        NO_ERROR();
        for (int i = 0; i < INSTANCES; i++)
            for (int n = 0; n < VERTICES; n++) {
                int vertex = indexed ? n + 3 : n + 2, drawn = !indexed;
                if (indexed) for (int j = 0; j < VERTICES; j++) drawn |= indices[j] == vertex;
                const uint32_t *x = got[0][i * VERTICES + n], *y = got[1][i * VERTICES + n];
                if (!drawn) { EXPECT(x[0] == 0xdeadbeef); continue; }
                uint32_t wanted[5] = {fetch(m, 0, 0, vertex, i), fetch(m, 0, 1, vertex, i), fetch(m, 1, 0, vertex, i), fetch(m, 1, 1, vertex, i), 0};
                for (int j = 0; j < 4; j++) wanted[4] |= fetch(m, 2, j, vertex, i) << (8 * j);
                uint32_t have[5] = {x[0], x[1], x[2], x[3], y[0]};
                for (int j = 0; j < 5; j++)
                    if (have[j] != wanted[j]) {
                        const Attrib *a = &m->attribs[j / 2];
                        const Point *p = &m->points[a->point];
                        fprintf(stderr, "step %d indexed %d vertex %d instance %d value %d is 0x%x, expected 0x%x (size %d type 0x%x relative %u; buffer %d offset %ld stride %d divisor %u)\n",
                            step, indexed, vertex, i, j, have[j], wanted[j], a->size, a->type, a->relative, p->buffer, (long)p->offset, p->stride, p->divisor);
                        exit(1);
                    }
            }
    }
}

static GLint attrib(GLuint k, GLenum name) { GLint v = -9; glGetVertexAttribiv(k, name, &v); NO_ERROR(); return v; }
static GLint point(GLuint k, GLenum name) { GLint v = -9; glGetIntegeri_v(name, k, &v); NO_ERROR(); return v; }

static void check_queries(const Model *m) {
    for (GLuint k = 0; k < 16; k++) {
        const Attrib *a = &m->attribs[k];
        const Point *own = &m->points[a->point], *p = &m->points[k];
        void *pointer = NULL;
        glGetVertexAttribPointerv(k, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
        EXPECT(attrib(k, GL_VERTEX_ATTRIB_ARRAY_SIZE) == a->size && attrib(k, GL_VERTEX_ATTRIB_ARRAY_TYPE) == (GLint)a->type);
        EXPECT(attrib(k, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED) == a->normalized && attrib(k, GL_VERTEX_ATTRIB_ARRAY_INTEGER) == a->integer);
        EXPECT(attrib(k, GL_VERTEX_ATTRIB_BINDING) == (GLint)a->point && attrib(k, GL_VERTEX_ATTRIB_RELATIVE_OFFSET) == (GLint)a->relative);
        EXPECT(attrib(k, GL_VERTEX_ATTRIB_ARRAY_STRIDE) == a->stride && (intptr_t)pointer == a->pointer);
        EXPECT(attrib(k, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING) == (own->buffer < 0 ? 0 : (GLint)buffers[own->buffer]));
        EXPECT(attrib(k, GL_VERTEX_ATTRIB_ARRAY_DIVISOR) == (GLint)own->divisor);
        EXPECT(point(k, GL_VERTEX_BINDING_OFFSET) == p->offset && point(k, GL_VERTEX_BINDING_STRIDE) == p->stride);
        EXPECT(point(k, GL_VERTEX_BINDING_DIVISOR) == (GLint)p->divisor && point(k, GL_VERTEX_BINDING_BUFFER) == (p->buffer < 0 ? 0 : (GLint)buffers[p->buffer]));
    }
}

// One random command on the current object and its model. Offsets are even: odd ones are drawn too, but rarely.
static void change(Model *m) {
    GLuint k = pick(USED), at = pick(POINTS), relative = pick(8) == 0 ? pick(40) : pick(10) * 4, divisor = pick(3) ? 0 : 1 + pick(4);
    GLint size;
    GLenum type;
    random_format((int)k, &size, &type);
    int b = (int)pick(3);
    intptr_t offset = pick(8) == 0 ? (intptr_t)pick(300) : (intptr_t)pick(80) * 4;
    GLsizei stride = pick(5) == 0 ? 0 : pick(8) == 0 ? 1 + (GLsizei)pick(40) : 4 * (1 + (GLsizei)pick(16));
    switch (pick(6)) {
        case 0: case 1:
            p_glBindVertexBuffer(at, buffers[b], offset, stride);
            m->points[at].buffer = b; m->points[at].offset = offset; m->points[at].stride = stride;
            break;
        case 2:
            if (k == 2) p_glVertexAttribFormat(k, size, type, GL_TRUE, relative);
            else p_glVertexAttribIFormat(k, size, type, relative);
            m->attribs[k].size = size; m->attribs[k].type = type; m->attribs[k].relative = relative;
            m->attribs[k].normalized = k == 2; m->attribs[k].integer = k != 2;
            break;
        case 3:
            p_glVertexAttribBinding(k, at);
            m->attribs[k].point = at;
            break;
        case 4:
            if (pick(2)) { p_glVertexBindingDivisor(at, divisor); m->points[at].divisor = divisor; }
            else { glVertexAttribDivisor(k, divisor); m->attribs[k].point = k; m->points[k].divisor = divisor; }
            break;
        default:
            glBindBuffer(GL_ARRAY_BUFFER, buffers[b]);
            if (k == 2) glVertexAttribPointer(k, size, type, GL_TRUE, stride, (const void *)offset);
            else glVertexAttribIPointer(k, size, type, stride, (const void *)offset);
            m->attribs[k] = (Attrib){size, type, k == 2, k != 2, 0, k, stride, offset};
            m->points[k].buffer = b; m->points[k].offset = offset; m->points[k].stride = stride ? stride : size * type_size(type);
    }
    NO_ERROR();
}

// Every attribute the program reads has a buffer, and its integer kind (a fresh object's formats are floats).
static void prepare(Model *m, GLuint elements) {
    fresh(m);
    check_queries(m);
    for (GLuint k = 0; k < USED; k++) {
        GLint size;
        GLenum type;
        random_format((int)k, &size, &type);
        if (k == 2) p_glVertexAttribFormat(k, size, type, GL_TRUE, 4 * k);
        else p_glVertexAttribIFormat(k, size, type, 4 * k);
        m->attribs[k] = (Attrib){size, type, k == 2, k != 2, 4 * k, k, 0, 0};
        glEnableVertexAttribArray(k);
    }
    for (int k = 0; k < POINTS; k++) {
        p_glBindVertexBuffer((GLuint)k, buffers[k % 3], 12 * k, 20);
        m->points[k] = (Point){k % 3, 12 * k, 20, 0};
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, elements);
    NO_ERROR();
}

static GLuint program_of(const char *vertex, const char *fragment) {
    GLuint program = glCreateProgram();
    const char *texts[2] = {vertex, fragment};
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint status = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    if (!status) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    NO_ERROR();
    return program;
}

static void errors(GLuint array) {
    GLint v = 0;
    glGetIntegerv(GL_MAX_VERTEX_ATTRIB_BINDINGS, &v);
    EXPECT(v >= 16);
    glGetIntegerv(GL_MAX_VERTEX_ATTRIB_RELATIVE_OFFSET, &v);
    EXPECT(v >= 2047);
    GLint relative = v;
    glGetIntegerv(GL_MAX_VERTEX_ATTRIB_STRIDE, &v);
    EXPECT(v >= 2048);
    GLint most = v;
    NO_ERROR();
    p_glBindVertexBuffer(16, buffers[0], 0, 4); ERROR_IS(GL_INVALID_VALUE);
    p_glBindVertexBuffer(0, buffers[0], -1, 4); ERROR_IS(GL_INVALID_VALUE);
    p_glBindVertexBuffer(0, buffers[0], 0, -1); ERROR_IS(GL_INVALID_VALUE);
    p_glBindVertexBuffer(0, buffers[0], 0, most + 1); ERROR_IS(GL_INVALID_VALUE);
    p_glBindVertexBuffer(0, 12345, 0, 4); ERROR_IS(GL_INVALID_OPERATION);
    p_glVertexAttribFormat(16, 4, GL_FLOAT, GL_FALSE, 0); ERROR_IS(GL_INVALID_VALUE);
    p_glVertexAttribFormat(0, 5, GL_FLOAT, GL_FALSE, 0); ERROR_IS(GL_INVALID_VALUE);
    p_glVertexAttribFormat(0, 4, GL_FLOAT, GL_FALSE, (GLuint)relative + 1); ERROR_IS(GL_INVALID_VALUE);
    p_glVertexAttribFormat(0, 4, GL_RGBA, GL_FALSE, 0); ERROR_IS(GL_INVALID_ENUM);
    p_glVertexAttribFormat(0, 3, GL_INT_2_10_10_10_REV, GL_FALSE, 0); ERROR_IS(GL_INVALID_OPERATION);
    p_glVertexAttribIFormat(0, 4, GL_FLOAT, 0); ERROR_IS(GL_INVALID_ENUM);
    p_glVertexAttribBinding(16, 0); ERROR_IS(GL_INVALID_VALUE);
    p_glVertexAttribBinding(0, 16); ERROR_IS(GL_INVALID_VALUE);
    p_glVertexBindingDivisor(16, 0); ERROR_IS(GL_INVALID_VALUE);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, most + 1, NULL); ERROR_IS(GL_INVALID_VALUE);
    glGetIntegeri_v(GL_VERTEX_BINDING_STRIDE, 16, &v); ERROR_IS(GL_INVALID_VALUE);
    // The default object takes none of the commands.
    glBindVertexArray(0);
    p_glBindVertexBuffer(0, buffers[0], 0, 4); ERROR_IS(GL_INVALID_OPERATION);
    p_glVertexAttribFormat(0, 4, GL_FLOAT, GL_FALSE, 0); ERROR_IS(GL_INVALID_OPERATION);
    p_glVertexAttribIFormat(0, 4, GL_INT, 0); ERROR_IS(GL_INVALID_OPERATION);
    p_glVertexAttribBinding(0, 0); ERROR_IS(GL_INVALID_OPERATION);
    p_glVertexBindingDivisor(0, 0); ERROR_IS(GL_INVALID_OPERATION);
    glBindVertexArray(array);
}

int main(void) {
#define LOAD(type, name) p_##name = (type)eglGetProcAddress(#name); EXPECT(p_##name);
    COMMANDS(LOAD)
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_ES_API));
    EGLConfig config;
    EGLint count = 0;
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_RED_SIZE, 8, EGL_NONE};
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    EGLSurface surface = eglCreatePbufferSurface(display, config, (EGLint[]){EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE});
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE});
    EXPECT(surface && context && eglMakeCurrent(display, surface, surface, context));

    GLuint framebuffer, targets[2];
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(2, targets);
    for (int k = 0; k < 2; k++) {
        glBindRenderbuffer(GL_RENDERBUFFER, targets[k]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32UI, VERTICES, INSTANCES);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + (GLenum)k, GL_RENDERBUFFER, targets[k]);
    }
    glDrawBuffers(2, (GLenum[]){GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1});
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, VERTICES, INSTANCES);
    GLuint program = program_of(
        "#version 310 es\n"
        "layout(location = 0) in highp uvec2 a; layout(location = 1) in highp ivec2 b; layout(location = 2) in highp vec4 c;\n"
        "uniform int base; flat out highp uvec4 x; flat out highp uint y;\n"
        "void main() { x = uvec4(a, uvec2(b)); y = packUnorm4x8(c); gl_PointSize = 1.0;\n"
        "    gl_Position = vec4((vec2(gl_VertexID - base, gl_InstanceID) + 0.5) / vec2(8, 5) * 2.0 - 1.0, 0, 1); }\n",
        "#version 310 es\n"
        "flat in highp uvec4 x; flat in highp uint y; layout(location = 0) out highp uvec4 first; layout(location = 1) out highp uvec4 second;\n"
        "void main() { first = x; second = uvec4(y, 0, 0, 0); }\n");
    glUseProgram(program);
    GLint base = glGetUniformLocation(program, "base");

    // The third buffer is only a name until glBindVertexBuffer makes it a buffer.
    glGenBuffers(3, buffers);
    GLuint elements, arrays[ARRAYS];
    glGenBuffers(1, &elements);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, elements);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices, GL_STATIC_DRAW);
    glGenVertexArrays(ARRAYS, arrays);
    static Model models[ARRAYS];
    for (int k = 0; k < ARRAYS; k++) { glBindVertexArray(arrays[k]); prepare(&models[k], elements); }
    for (int k = 0; k < 3; k++) {
        EXPECT(glIsBuffer(buffers[k]));
        for (int j = 0; j < BYTES; j++) data[k][j] = (uint8_t)pick(256);
        glBindBuffer(GL_ARRAY_BUFFER, buffers[k]);
        glBufferData(GL_ARRAY_BUFFER, BYTES, data[k], GL_STATIC_DRAW);
    }
    int current = ARRAYS - 1;
    draw_and_check(&models[current], -1, base);
    for (int step = 0; step < 400; step++) {
        if (pick(6) == 0) { current = (int)pick(ARRAYS); glBindVertexArray(arrays[current]); }
        for (GLuint n = pick(4) + 1; n; n--) change(&models[current]);
        draw_and_check(&models[current], step, base);
        if (step % 16 == 0) check_queries(&models[current]);
    }
    check_queries(&models[current]);
    errors(arrays[current]);
    check_queries(&models[current]);

    // A deleted buffer leaves the current object's binding points, which then draw nothing; other objects keep it.
    for (GLuint k = 0; k < USED; k++) p_glVertexAttribBinding(k, k);
    for (GLuint k = 0; k < USED; k++) p_glBindVertexBuffer(k, buffers[k], 64, 16);
    glDeleteBuffers(1, &buffers[1]);
    EXPECT(point(1, GL_VERTEX_BINDING_BUFFER) == 0 && point(1, GL_VERTEX_BINDING_OFFSET) == 64 && attrib(1, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING) == 0);
    glDrawArrays(GL_POINTS, 0, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    int other = (current + 1) % ARRAYS;
    glBindVertexArray(arrays[other]);
    draw_and_check(&models[other], 1000, base);
    p_glBindVertexBuffer(1, buffers[1], 0, 4);
    ERROR_IS(GL_INVALID_OPERATION);
    glDeleteVertexArrays(ARRAYS, arrays);
    NO_ERROR();

    EGLContext older = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE});
    EXPECT(older && eglMakeCurrent(display, surface, surface, older));
    GLuint array;
    GLint v = 0;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    p_glVertexAttribBinding(0, 0); ERROR_IS(GL_INVALID_OPERATION);
    p_glBindVertexBuffer(0, 0, 0, 0); ERROR_IS(GL_INVALID_OPERATION);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_BINDING, &v); ERROR_IS(GL_INVALID_ENUM);
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(display);
    puts("ok");
    return 0;
}
