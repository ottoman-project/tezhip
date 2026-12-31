// Tezhip's indirect draws in an ES 3.1 context. A 16 by 16 surface's pixels are found from each draw's
// parameters here: points mark the pixel of their vertex (gl_VertexID and an attribute both) and instance, and each other
// mode covers a shape worked out by hand. Every draw is made with parameters the host wrote and with parameters a dispatch
// of the same submission wrote; then restart indices, bytes, first index and base vertex, a draw reading what another's
// stage wrote after a barrier, and the errors.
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
static PFNGLDISPATCHCOMPUTEPROC dispatch;
static PFNGLMEMORYBARRIERPROC barrier;
static PFNGLDRAWARRAYSINDIRECTPROC arrays_indirect;
static PFNGLDRAWELEMENTSINDIRECTPROC elements_indirect;

static GLuint program_of(int count, const GLenum *stages, const char **texts) {
    GLuint program = glCreateProgram();
    for (int k = 0; k < count; k++) {
        GLuint shader = glCreateShader(stages[k]);
        NO_ERROR();
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        GLint type = 0;
        glGetShaderiv(shader, GL_SHADER_TYPE, &type);
        EXPECT(type == (GLint)stages[k]);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    NO_ERROR();
    return program;
}

static GLuint compute_of(const char *text) {
    GLenum stage = GL_COMPUTE_SHADER;
    return program_of(1, &stage, &text);
}

static GLuint buffer_of(GLsizeiptr bytes, const void *data) {
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, bytes, data, GL_DYNAMIC_COPY);
    NO_ERROR();
    return buffer;
}


enum { side = 16 };

// Copies the parameters: what the GPU still writes when the draw is recorded.
static const char *copying =
    "#version 310 es\n"
    "layout(local_size_x = 1) in;\n"
    "layout(std430, binding = 0) readonly buffer From { uint from[]; };\n"
    "layout(std430, binding = 1) writeonly buffer To { uint to[]; };\n"
    "void main() { to[gl_GlobalInvocationID.x] = from[gl_GlobalInvocationID.x]; }\n";
// A vertex at the center of the pixel its attribute names, moved up 4 rows an instance.
static const char *placing =
    "#version 310 es\n"
    "layout(location = 0) in vec2 pixel;\n"
    "out highp vec4 mark;\n"
    "void main() {\n"
    "    gl_Position = vec4((pixel + vec2(0.5, 0.5 + 4.0 * float(gl_InstanceID))) / 8.0 - 1.0, 0.0, 1.0);\n"
    "    gl_PointSize = 1.0;\n"
    "    mark = vec4(float(gl_VertexID), float(gl_InstanceID), 255.0, 255.0) / 255.0;\n"
    "}\n";
static const char *marking = "#version 310 es\nin highp vec4 mark;\nout highp vec4 color;\nvoid main() { color = mark; }\n";
static const char *flooding = "#version 310 es\nout highp vec4 color;\nvoid main() { color = vec4(1); }\n";
// Its fragments write the next draw's parameters.
static const char *arming =
    "#version 310 es\n"
    "layout(std430, binding = 1) writeonly buffer To { uint to[4]; };\n"
    "out highp vec4 color;\n"
    "void main() { to[0] = 3u; to[1] = 1u; to[2] = 20u; to[3] = 0u; color = vec4(1); }\n";

static GLuint host_words, gpu_words, copy_program;
static uint32_t got[side * side], wanted[side * side];

static void clear(void) {
    glClear(GL_COLOR_BUFFER_BIT);
    memset(wanted, 0, sizeof wanted);
}

static void compare(const char *what, int written) {
    glReadPixels(0, 0, side, side, GL_RGBA, GL_UNSIGNED_BYTE, got);
    NO_ERROR();
    for (int i = 0; i < side * side; i++)
        if (got[i] != wanted[i]) {
            fprintf(stderr, "%s, %s parameters: pixel %d,%d: %08x, expected %08x\n", what, written ? "GPU's" : "host's", i % side, i / side, got[i], wanted[i]);
            exit(1);
        }
}

// Gives the draw's parameters at byte 8 of the bound indirect buffer: the host's, or (written) a dispatch's copy of them.
static void *give(const uint32_t *words, int count, int written) {
    uint32_t padded[8] = {77, 77, 0, 0, 0, 0, 0, 0};
    memcpy(padded + 2, words, count * 4);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, host_words);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof padded, padded);
    if (written) {
        GLint program = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glUseProgram(copy_program);
        dispatch(8, 1, 1);
        barrier(GL_COMMAND_BARRIER_BIT);
        glUseProgram(program);
    }
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, written ? gpu_words : host_words);
    return (void *)8;
}

static void arrays(GLenum mode, uint32_t count, uint32_t instances, uint32_t first, int written) {
    const uint32_t words[4] = {count, instances, first, 0};
    arrays_indirect(mode, give(words, 4, written));
}

static void elements(GLenum mode, GLenum type, uint32_t count, uint32_t instances, uint32_t first, int32_t base, int written) {
    const uint32_t words[5] = {count, instances, first, (uint32_t)base, 0};
    elements_indirect(mode, type, give(words, 5, written));
}

static void point(int vertex, int instance) { wanted[vertex + side * 4 * instance] = 0xffff0000u | instance << 8 | vertex; }
static void flood(int x0, int y0, int x1, int y1) { for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) wanted[y * side + x] = 0xffffffffu; }

int main(void) {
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
    dispatch = (PFNGLDISPATCHCOMPUTEPROC)eglGetProcAddress("glDispatchCompute");
    barrier = (PFNGLMEMORYBARRIERPROC)eglGetProcAddress("glMemoryBarrier");
    arrays_indirect = (PFNGLDRAWARRAYSINDIRECTPROC)eglGetProcAddress("glDrawArraysIndirect");
    elements_indirect = (PFNGLDRAWELEMENTSINDIRECTPROC)eglGetProcAddress("glDrawElementsIndirect");
    EXPECT(dispatch && barrier && arrays_indirect && elements_indirect);
    glClearColor(0, 0, 0, 0);
    host_words = buffer_of(32, NULL);
    gpu_words = buffer_of(32, NULL);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, host_words);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, gpu_words);
    copy_program = compute_of(copying);
    const GLenum stages[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *mark_texts[2] = {placing, marking}, *flood_texts[2] = {placing, flooding}, *arm_texts[2] = {placing, arming};
    GLuint marks = program_of(2, stages, mark_texts), floods = program_of(2, stages, flood_texts), arms = program_of(2, stages, arm_texts);

    // Vertices 0 to 15 along the first row; 16 on, corners (pixel corners: half a pixel off the centers) of a square from
    // (0, 0) to (8, 8) in strip order, then in ring order; 24 to 26 a triangle over everything.
    float corners[32][2] = {{0}};
    for (int i = 0; i < 16; i++) corners[i][0] = (float)i;
    const float square[8][2] = {{-.5f, -.5f}, {7.5f, -.5f}, {-.5f, 7.5f}, {7.5f, 7.5f}, {-.5f, -.5f}, {7.5f, -.5f}, {7.5f, 7.5f}, {-.5f, 7.5f}};
    memcpy(corners[16], square, sizeof square);
    corners[24][0] = corners[24][1] = corners[25][1] = corners[26][0] = -.5f;
    corners[25][0] = corners[26][1] = 31.5f;
    // The loop's square, on pixel centers.
    const float ring[4][2] = {{2, 2}, {9, 2}, {9, 9}, {2, 9}};
    memcpy(corners[28], ring, sizeof ring);
    GLuint array = 0, vertices = buffer_of(sizeof corners, corners), indices = 0;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glBindBuffer(GL_ARRAY_BUFFER, vertices);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    // Indices of each size: 0 to 7, then two strips of the square with a restart between (the second one's degenerate).
    uint32_t wide[16];
    uint16_t narrow[16];
    uint8_t bytes[16];
    const uint32_t named[16] = {0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 0xffffffffu, 19, 18, 17, 0xffffffffu};
    for (int i = 0; i < 16; i++) { wide[i] = named[i]; narrow[i] = (uint16_t)named[i]; bytes[i] = (uint8_t)named[i]; }
    const GLenum types[3] = {GL_UNSIGNED_INT, GL_UNSIGNED_SHORT, GL_UNSIGNED_BYTE};
    const void *data[3] = {wide, narrow, bytes};
    const GLsizeiptr sizes[3] = {sizeof wide, sizeof narrow, sizeof bytes};
    glGenBuffers(1, &indices);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);

    for (int written = 0; written < 2; written++) {
        glUseProgram(marks);
        clear();
        arrays(GL_POINTS, 5, 3, 2, written);
        for (int k = 0; k < 3; k++) for (int v = 2; v < 7; v++) point(v, k);
        compare("points", written);
        clear();
        arrays(GL_POINTS, 5, 0, 2, written);
        compare("no instances", written);
        for (int t = 0; t < 3; t++) {
            glUseProgram(marks);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizes[t], data[t], GL_STATIC_DRAW);
            clear();
            elements(GL_POINTS, types[t], 4, 2, 3, 5, written);
            for (int k = 0; k < 2; k++) for (int v = 8; v < 12; v++) point(v, k);
            compare("indexed points", written);
            clear();
            elements(GL_POINTS, types[t], 3, 1, 5, -4, written);
            for (int v = 1; v < 4; v++) point(v, 0);
            compare("a negative base vertex", written);
            glUseProgram(floods);
            clear();
            elements(GL_TRIANGLES, types[t], 3, 1, 8, 0, written);
            for (int y = 0; y < 8; y++) flood(0, y, 7 - y, y + 1);
            glReadPixels(0, 0, side, side, GL_RGBA, GL_UNSIGNED_BYTE, got);
            // (The diagonal's own pixels are the fill rule's.)
            for (int y = 0; y < 8; y++) wanted[y * side + 7 - y] = got[y * side + 7 - y];
            compare("an indexed triangle", written);
            glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
            clear();
            elements(GL_TRIANGLE_STRIP, types[t], 7, 1, 8, 0, written);
            flood(0, 0, 8, 8);
            compare("a restarted strip", written);
            clear();
            elements(GL_TRIANGLES, types[t], 7, 1, 8, 0, written);
            flood(0, 0, 8, 8);
            compare("a restarted list", written);
            glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
        }
        glUseProgram(floods);
        clear();
        arrays(GL_TRIANGLES, 3, 1, 24, written);
        flood(0, 0, side, side);
        compare("a triangle", written);
        clear();
        arrays(GL_TRIANGLE_STRIP, 4, 2, 16, written);
        flood(0, 0, 8, 12);
        compare("a strip", written);
        clear();
        arrays(GL_TRIANGLE_FAN, 4, 2, 20, written);
        flood(0, 0, 8, 12);
        compare("a fan", written);
        clear();
        arrays(GL_LINE_LOOP, 4, 1, 28, written);
        flood(2, 2, 10, 3); flood(2, 9, 10, 10); flood(2, 2, 3, 10); flood(9, 2, 10, 10);
        compare("a loop", written);
    }

    // Parameters another draw of the pass wrote, a barrier between.
    clear();
    const uint32_t none[4] = {0, 0, 0, 0};
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, gpu_words);
    glBufferSubData(GL_DRAW_INDIRECT_BUFFER, 0, sizeof none, none);
    glUseProgram(arms);
    glDrawArrays(GL_TRIANGLES, 16, 3);
    barrier(GL_COMMAND_BARRIER_BIT);
    glUseProgram(floods);
    glClear(GL_COLOR_BUFFER_BIT);
    arrays_indirect(GL_TRIANGLES, NULL);
    glReadPixels(0, 0, side, side, GL_RGBA, GL_UNSIGNED_BYTE, got);
    // Vertices 20 to 22: (0, 0), (8, 0), (8, 8): under the diagonal, whose own pixels are the fill rule's.
    memset(wanted, 0, sizeof wanted);
    for (int y = 0; y < 8; y++) { flood(y + 1, y, 8, y + 1); wanted[y * side + y] = got[y * side + y]; }
    compare("a draw's parameters", 1);

    arrays_indirect(GL_TRIANGLES, (void *)2);
    ERROR_IS(GL_INVALID_VALUE);
    arrays_indirect(0x1234, NULL);
    ERROR_IS(GL_INVALID_ENUM);
    elements_indirect(GL_TRIANGLES, GL_FLOAT, NULL);
    ERROR_IS(GL_INVALID_ENUM);
    arrays_indirect(GL_TRIANGLES, (void *)20);          // past the buffer's end
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(glMapBufferRange(GL_DRAW_INDIRECT_BUFFER, 0, 4, GL_MAP_READ_BIT) != NULL);
    arrays_indirect(GL_TRIANGLES, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glUnmapBuffer(GL_DRAW_INDIRECT_BUFFER);
    glUseProgram(copy_program);                         // no stage to draw with
    arrays_indirect(GL_TRIANGLES, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glUseProgram(floods);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    elements_indirect(GL_TRIANGLES, GL_UNSIGNED_INT, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(3);                       // a client array
    arrays_indirect(GL_TRIANGLES, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glDisableVertexAttribArray(3);
    arrays_indirect(GL_TRIANGLES, NULL);
    NO_ERROR();
    glBindVertexArray(0);                               // no array object
    arrays_indirect(GL_TRIANGLES, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindVertexArray(array);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
    arrays_indirect(GL_TRIANGLES, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, context);
    eglDestroySurface(display, surface);
    EXPECT(eglTerminate(display));
    puts("indirect: draws with the host's and the GPU's parameters match in every mode");
    return 0;
}
