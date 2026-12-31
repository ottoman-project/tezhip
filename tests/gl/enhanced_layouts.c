// GLSL 4.40's enhanced layouts: block members placed by offset and align, inputs and outputs that share a
// location by component, transform feedback laid out in the shader, what the program interface queries answer of them, and
// what the compiler and the linker refuse.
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
#define GL_LOCATION_COMPONENT 0x934A
#define GL_TRANSFORM_FEEDBACK_BUFFER_INDEX 0x934B
#define GL_TRANSFORM_FEEDBACK_BUFFER_STRIDE 0x934C
#define GL_DOUBLE 0x140A
#define SIZE 8

static int on_metal = 0;

// A program of the texts given, in pipeline order; 0 with its log in `log` when one does not compile or they do not link.
static char log_text[4096];
static const char *tessellation[2];     // the control and evaluation stages of the programs made while they are set
static GLuint made_of(const char *vs, const char *gs, const char *fs) {
    const char *texts[5] = {vs, tessellation[0], tessellation[1], gs, fs};
    const GLenum kinds[5] = {GL_VERTEX_SHADER, GL_TESS_CONTROL_SHADER, GL_TESS_EVALUATION_SHADER, GL_GEOMETRY_SHADER, GL_FRAGMENT_SHADER};
    GLuint program = glCreateProgram();
    GLint status = 0;
    for (int k = 0; k < 5; k++) {
        if (!texts[k]) continue;
        GLuint shader = glCreateShader(kinds[k]);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        glGetShaderInfoLog(shader, sizeof log_text, NULL, log_text);
        if (!status) return 0;
        glAttachShader(program, shader);
    }
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    glGetProgramInfoLog(program, sizeof log_text, NULL, log_text);
    return status ? program : 0;
}

static GLuint program_of(const char *vs, const char *gs, const char *fs, int line) {
    GLuint program = made_of(vs, gs, fs);
    if (!program) { fprintf(stderr, "line %d: %s\n", line, log_text); exit(1); }
    return program;
}
#define PROGRAM(vs, gs, fs) program_of(vs, gs, fs, __LINE__)

static void pixel_is(int r, int g, int b, int a, int line) {
    uint8_t p[4];
    glReadPixels(SIZE / 2, SIZE / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    if (abs(p[0] - r) > 1 || abs(p[1] - g) > 1 || abs(p[2] - b) > 1 || abs(p[3] - a) > 1) {
        fprintf(stderr, "line %d: pixel is %d %d %d %d, expected %d %d %d %d\n", line, p[0], p[1], p[2], p[3], r, g, b, a);
        exit(1);
    }
}

static GLint resource(GLuint program, GLenum interface, const char *name, GLenum property) {
    GLuint index = glGetProgramResourceIndex(program, interface, name);
    if (index == GL_INVALID_INDEX) { fprintf(stderr, "no resource %s\n", name); exit(1); }
    GLint value = -99;
    glGetProgramResourceiv(program, interface, index, 1, &property, 1, NULL, &value);
    NO_ERROR();
    return value;
}

static GLuint buffer_of(GLenum target, GLuint binding, size_t bytes, const void *data) {
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBufferBase(target, binding, buffer);
    glBufferData(target, (GLsizeiptr)bytes, data, GL_DYNAMIC_DRAW);
    return buffer;
}

#define WHOLE "void place() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0, 1); }\n"
static const char *whole = "#version 440 core\n" WHOLE "void main() { place(); }";

// Members at the offsets and alignments their layouts give, in uniform and storage blocks.
static void offsets(void) {
    const char *fs = "#version 440 core\n"
        "layout(std140, binding = 0) uniform U {\n"
        "    layout(offset = 32) float a;\n"
        "    layout(offset = 12 + 32) float b;\n"
        "    layout(align = 64) vec2 c;\n"
        "    float d;\n"
        "    layout(offset = 96, align = 64) vec4 e;\n"
        "} u;\n"
        "layout(std430, binding = 1, align = 16) buffer S { float x; float y; layout(offset = 48) vec2 z; float w[]; } s;\n"
        "layout(location = 0) out vec4 o;\n"
        "void main() { o = vec4(u.a, u.b + s.y, u.c.y + u.d, u.e.x + s.z.y + s.w[1]); }\n";
    GLuint program = PROGRAM(whole, NULL, fs);
    EXPECT(resource(program, GL_UNIFORM, "U.a", GL_OFFSET) == 32);
    EXPECT(resource(program, GL_UNIFORM, "U.b", GL_OFFSET) == 44);
    EXPECT(resource(program, GL_UNIFORM, "U.c", GL_OFFSET) == 64);
    EXPECT(resource(program, GL_UNIFORM, "U.d", GL_OFFSET) == 72);
    EXPECT(resource(program, GL_UNIFORM, "U.e", GL_OFFSET) == 128);
    EXPECT(resource(program, GL_UNIFORM_BLOCK, "U", GL_BUFFER_DATA_SIZE) == 144);
    EXPECT(resource(program, GL_BUFFER_VARIABLE, "S.x", GL_OFFSET) == 0);
    EXPECT(resource(program, GL_BUFFER_VARIABLE, "S.y", GL_OFFSET) == 16);
    EXPECT(resource(program, GL_BUFFER_VARIABLE, "S.z", GL_OFFSET) == 48);
    EXPECT(resource(program, GL_BUFFER_VARIABLE, "S.w", GL_OFFSET) == 64);
    float u[36] = {0}, s[20] = {0};
    for (int k = 0; k < 36; k++) u[k] = 100;
    for (int k = 0; k < 20; k++) s[k] = 100;
    u[8] = 0.2f; u[11] = 0.1f; u[17] = 0.25f; u[18] = 0.35f; u[32] = 0.1f;
    s[4] = 0.3f; s[13] = 0.3f; s[17] = 0.4f;
    GLuint buffers[2] = {buffer_of(GL_UNIFORM_BUFFER, 0, sizeof u, u), buffer_of(GL_SHADER_STORAGE_BUFFER, 1, sizeof s, s)};
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(51, 102, 153, 204, __LINE__);
    glDeleteBuffers(2, buffers);
    NO_ERROR();
}

// Several varyings, block members, fragment outputs and attributes in one location.
static void components(void) {
    const char *vs = "#version 440 core\n" WHOLE
        "layout(location = 1, component = 0) out float a;\n"
        "layout(location = 1, component = 2) out vec2 b;\n"
        "layout(location = 1, component = 1) out float c;\n"
        "layout(location = 2, component = 3) flat out int d;\n"
        "layout(location = 2, component = 0) flat out ivec3 e;\n"
        "layout(location = 3, component = 1) out float f[2];\n"
        "layout(location = 3, component = 2) out vec2 g[2];\n"
        "layout(location = 5) out Block { layout(component = 1) vec3 h; layout(location = 7, component = 3) float i; } block;\n"
        "void main() { place(); a = 0.1; b = vec2(0.2, 0.3); c = 0.4; d = 5; e = ivec3(1, 2, 3); f = float[2](0.5, 0.6);\n"
        "    g = vec2[2](vec2(0.7, 0.8), vec2(0.9, 1.0)); block.h = vec3(1, 2, 3); block.i = 4; }\n";
    const char *fs = "#version 440 core\n"
        "layout(location = 1, component = 2) in vec2 bee;\n"
        "layout(location = 1, component = 0) in float ay;\n"
        "layout(location = 1, component = 1) in float cee;\n"
        "layout(location = 2, component = 0) flat in ivec3 ee;\n"
        "layout(location = 2, component = 3) flat in int dee;\n"
        "layout(location = 3, component = 1) in float ef[2];\n"
        "layout(location = 3, component = 2) in vec2 gee[2];\n"
        "layout(location = 5) in Block { layout(component = 1) vec3 h; layout(location = 7, component = 3) float i; } block;\n"
        "layout(location = 0, component = 0) out vec2 low;\n"
        "layout(location = 0, component = 2) out float third;\n"
        "layout(location = 0, component = 3) out float last;\n"
        "bool is(float x, float y) { return abs(x - y) < 0.001; }\n"
        "void main() {\n"
        "    low = vec2(is(ay, 0.1) && is(bee.x, 0.2) && is(bee.y, 0.3) && is(cee, 0.4) ? 0.2 : 0, ee == ivec3(1, 2, 3) && dee == 5 ? 0.4 : 0);\n"
        "    third = is(ef[0], 0.5) && is(ef[1], 0.6) && is(gee[0].x, 0.7) && is(gee[0].y, 0.8) && is(gee[1].x, 0.9) && is(gee[1].y, 1.0) ? 0.6 : 0;\n"
        "    last = is(block.h.x, 1) && is(block.h.y, 2) && is(block.h.z, 3) && is(block.i, 4) ? 0.8 : 0; }\n";
    GLuint program = PROGRAM(vs, NULL, fs);
    EXPECT(resource(program, GL_PROGRAM_OUTPUT, "third", GL_LOCATION_COMPONENT) == 2);
    EXPECT(resource(program, GL_PROGRAM_OUTPUT, "low", GL_LOCATION_COMPONENT) == 0);
    EXPECT(resource(program, GL_PROGRAM_OUTPUT, "last", GL_LOCATION) == 0);
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(51, 102, 153, 204, __LINE__);
    NO_ERROR();
    // Doubles, two to a location.
    program = PROGRAM("#version 440 core\n" WHOLE
        "layout(location = 0, component = 0) flat out double a;\n"
        "layout(location = 0, component = 2) flat out double b;\n"
        "layout(location = 1, component = 2) flat out double c[2];\n"
        "layout(location = 1, component = 0) flat out double d[2];\n"
        "void main() { place(); a = 0.1lf; b = 0.2lf; c = double[2](0.3lf, 0.4lf); d = double[2](0.5lf, 0.6lf); }\n", NULL,
        "#version 440 core\n"
        "layout(location = 0, component = 0) flat in double a;\n"
        "layout(location = 0, component = 2) flat in double b;\n"
        "layout(location = 1, component = 2) flat in double c[2];\n"
        "layout(location = 1, component = 0) flat in double d[2];\n"
        "out vec4 o;\n"
        "void main() { o = vec4(a == 0.1lf && b == 0.2lf ? 0.2 : 0, c[0] == 0.3lf && c[1] == 0.4lf ? 0.4 : 0, d[0] == 0.5lf && d[1] == 0.6lf ? 0.6 : 0, 1); }\n");
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(51, 102, 153, 255, __LINE__);
    NO_ERROR();
    // Attributes: two inputs fed by one array.
    program = PROGRAM("#version 440 core\n" WHOLE
        "layout(location = 2, component = 0) in vec2 low;\n"
        "layout(location = 2, component = 3) in float last;\n"
        "layout(location = 2, component = 2) in float third;\n"
        "out vec4 color;\n"
        "void main() { place(); color = vec4(third, last, low); }\n", NULL,
        "#version 440 core\nin vec4 color;\nout vec4 o;\nvoid main() { o = color; }\n");
    EXPECT(resource(program, GL_PROGRAM_INPUT, "last", GL_LOCATION_COMPONENT) == 3);
    const float values[12] = {0.2f, 0.4f, 0.6f, 0.8f, 0.2f, 0.4f, 0.6f, 0.8f, 0.2f, 0.4f, 0.6f, 0.8f};
    GLuint buffer;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof values, values, GL_STATIC_DRAW);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(2);
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(153, 204, 51, 102, __LINE__);
    glDisableVertexAttribArray(2);
    glDeleteBuffers(1, &buffer);
    NO_ERROR();
}

// Captures laid out in the shader: from a vertex stage, then a geometry stage.
static void captures(void) {
    if (!on_metal) return;     // (no transform feedback there)
    const char *vs = "#version 440 core\n"
        "layout(xfb_buffer = 1, xfb_stride = 32) out;\n"
        "struct Pair { float p; vec2 q; };\n"
        "layout(xfb_buffer = 0, xfb_offset = 4) out float a;\n"
        "layout(xfb_offset = 16) out vec3 b;\n"
        "layout(xfb_offset = 0) out Pair pair;\n"
        "layout(xfb_buffer = 0, xfb_offset = 8, xfb_stride = 48) out gl_PerVertex { vec4 gl_Position; };\n"
        "layout(xfb_buffer = 0, xfb_offset = 24) out Block { float c; layout(xfb_offset = 32) float d[2]; float e; } block;\n"
        "out float unseen;\n"
        "void main() { float v = float(gl_VertexID); a = v + 0.5; b = vec3(v, v + 1, v + 2); pair.p = v * 10; pair.q = vec2(v, -v);\n"
        "    gl_Position = vec4(v, 0, 0, 1); block.c = 7; block.d = float[2](8, 9); block.e = v; unseen = 1; }\n";
    const char *fs = "#version 440 core\nout vec4 o;\nvoid main() { o = vec4(1); }\n";
    GLuint program = PROGRAM(vs, NULL, fs);
    GLint count = 0, value[8];
    glGetProgramInterfaceiv(program, GL_TRANSFORM_FEEDBACK_BUFFER, GL_ACTIVE_RESOURCES, &count);
    EXPECT(count == 2);
    glGetProgramInterfaceiv(program, GL_TRANSFORM_FEEDBACK_BUFFER, GL_MAX_NUM_ACTIVE_VARIABLES, &count);
    EXPECT(count == 5);
    glGetProgramInterfaceiv(program, GL_TRANSFORM_FEEDBACK_VARYING, GL_ACTIVE_RESOURCES, &count);
    EXPECT(count == 8);
    glGetProgramInterfaceiv(program, GL_TRANSFORM_FEEDBACK_BUFFER, GL_MAX_NAME_LENGTH, &count);
    ERROR_IS(GL_INVALID_OPERATION);
    const GLenum asked[] = {GL_BUFFER_BINDING, GL_TRANSFORM_FEEDBACK_BUFFER_STRIDE, GL_NUM_ACTIVE_VARIABLES, GL_ACTIVE_VARIABLES};
    GLsizei length = 0;
    glGetProgramResourceiv(program, GL_TRANSFORM_FEEDBACK_BUFFER, 1, 4, asked, 8, &length, value);
    NO_ERROR();
    EXPECT(length == 6 && value[0] == 1 && value[1] == 32 && value[2] == 3 && value[3] == 5 && value[5] == 7);
    EXPECT(resource(program, GL_TRANSFORM_FEEDBACK_VARYING, "gl_Position", GL_OFFSET) == 8);
    EXPECT(resource(program, GL_TRANSFORM_FEEDBACK_VARYING, "pair.q", GL_OFFSET) == 4);
    EXPECT(resource(program, GL_TRANSFORM_FEEDBACK_VARYING, "pair.q", GL_TRANSFORM_FEEDBACK_BUFFER_INDEX) == 1);
    EXPECT(resource(program, GL_TRANSFORM_FEEDBACK_VARYING, "Block.e", GL_OFFSET) == 40);
    GLuint buffers[2] = {buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 48 * 2, NULL), buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, 1, 32 * 2, NULL)};
    glUseProgram(program);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 3, 2);
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    NO_ERROR();
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[0]);
    const float *f = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 48 * 2, GL_MAP_READ_BIT);
    EXPECT(f && f[13] == 4.5f && f[14] == 4 && f[17] == 1 && f[18] == 7 && f[20] == 8 && f[21] == 9 && f[22] == 4 && f[1] == 3.5f);
    glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    f = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 32 * 2, GL_MAP_READ_BIT);
    EXPECT(f && f[8] == 40 && f[9] == 4 && f[10] == -4 && f[12] == 4 && f[13] == 5 && f[14] == 6 && f[0] == 30);
    glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    glDeleteBuffers(2, buffers);
    // A geometry stage's, the vertex stage's own left alone, and a double.
    program = PROGRAM("#version 440 core\nlayout(xfb_offset = 0) out float a;\nvoid main() { a = float(gl_VertexID); gl_Position = vec4(0, 0, 0, 1); }\n",
        "#version 440 core\nlayout(points) in;\nlayout(points, max_vertices = 2) out;\nin float a[];\n"
        "layout(xfb_buffer = 2, xfb_offset = 8) out double wide;\nlayout(xfb_buffer = 2, xfb_offset = 0) out float narrow;\n"
        "void main() { for (int k = 0; k < 2; k++) { wide = double(a[0]) + 0.1lf; narrow = float(k); gl_Position = vec4(0, 0, 0, 1); EmitVertex(); } }\n", fs);
    GLuint buffer = buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, 2, 64, NULL);
    glUseProgram(program);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 1, 2);
    glEndTransformFeedback();
    NO_ERROR();
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
    const double *d = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 64, GL_MAP_READ_BIT);
    EXPECT(d && d[1] == 1 + 0.1 && d[3] == 1 + 0.1 && d[5] == 2 + 0.1 && d[7] == 2 + 0.1);
    EXPECT(((const float *)d)[0] == 0 && ((const float *)d)[4] == 1 && ((const float *)d)[12] == 1);
    glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    glDeleteBuffers(1, &buffer);
}

// What stages pass each other in more locations than most programs do, and in locations several share.
static void passing(void) {
    // A structure of doubles and others at a location, two doubles a location.
    glUseProgram(PROGRAM("#version 440 core\n" WHOLE
        "struct Mixed { double d; vec3 v; dvec3 w; int i; mat2 m; };\nlayout(location = 0) flat out Mixed mixed[2];\nlayout(location = 14) out vec4 last;\n"
        "void main() { place(); for (int k = 0; k < 2; k++) { mixed[k].d = 0.1lf + k; mixed[k].v = vec3(1, 2, 3) + k; mixed[k].w = dvec3(4.1lf, 5, 6.1lf) + k;\n"
        "    mixed[k].i = -7 - k; mixed[k].m = mat2(8, 9, 10, 11 + k); } last = vec4(0.5); }\n", NULL,
        "#version 440 core\nstruct Mixed { double d; vec3 v; dvec3 w; int i; mat2 m; };\nlayout(location = 0) flat in Mixed mixed[2];\nlayout(location = 14) in vec4 last;\nout vec4 o;\n"
        "void main() { bool good = true; for (int k = 0; k < 2; k++) good = good && mixed[k].d == 0.1lf + k && mixed[k].v == vec3(1, 2, 3) + k &&\n"
        "    mixed[k].w == dvec3(4.1lf, 5, 6.1lf) + k && mixed[k].i == -7 - k && mixed[k].m == mat2(8, 9, 10, 11 + k);\n    o = vec4(good, last.x, 0, 1); }\n"));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    NO_ERROR();
    pixel_is(255, 128, 0, 255, __LINE__);
    if (!on_metal) return;     // (no geometry or tessellation stage there)
    // A vertex stage's outputs past location 15, and attributes that share a location, read ahead of a geometry stage.
    const char *flat = "#version 440 core\nin vec4 color;\nout vec4 o;\nvoid main() { o = color; }\n";
    const float data[] = {0.25f, 0.5f, 0.75f, 1.0f};
    const double wide[] = {0.125, 0.1};
    GLuint buffers[2];
    glGenBuffers(1, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof data + sizeof wide, NULL, GL_STATIC_DRAW);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof data, data);
    glBufferSubData(GL_ARRAY_BUFFER, sizeof data, sizeof wide, wide);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    glVertexAttribDivisor(1, 1);
    glEnableVertexAttribArray(1);
    void (*long_pointer)(GLuint, GLint, GLenum, GLsizei, const void *) = (void (*)(GLuint, GLint, GLenum, GLsizei, const void *))eglGetProcAddress("glVertexAttribLPointer");
    long_pointer(3, 2, GL_DOUBLE, 0, (const void *)sizeof data);
    glVertexAttribDivisor(3, 1);
    glEnableVertexAttribArray(3);
    glUseProgram(PROGRAM("#version 440 core\nlayout(location = 1) in float x;\nlayout(location = 1, component = 1) in vec3 yzw;\n"
        "layout(location = 3) in double a;\nlayout(location = 3, component = 2) in double b;\n"
        "layout(location = 0) out vec4 many[16];\nout uint good;\nvoid main() { for (int k = 0; k < 16; k++) many[k] = vec4(k); many[15] = vec4(x, yzw);\n"
        "    good = uint(a == 0.125lf && b == 0.1lf); gl_Position = vec4(0, 0, 0, 1); }\n",
        "#version 440 core\nlayout(points) in;\nlayout(triangle_strip, max_vertices = 4) out;\nlayout(location = 0) in vec4 many[][16];\nin uint good[];\nout vec4 color;\n"
        "void main() { for (int k = 0; k < 4; k++) { color = good[0] == 1u && many[0][14] == vec4(14) ? many[0][15] : vec4(0);\n"
        "    gl_Position = vec4(vec2(k & 1, k >> 1) * 2 - 1, 0, 1); EmitVertex(); } }\n", flat));
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 1);
    NO_ERROR();
    pixel_is(64, 128, 191, 255, __LINE__);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(3);
    glDeleteBuffers(1, buffers);
    // Isolines, which a mesh function of Tezhip's draws, whose vertices pass more than its largest batch of them could hold.
    tessellation[0] = "#version 440 core\nlayout(vertices = 2) out;\nvoid main() { gl_TessLevelOuter[0] = 64; gl_TessLevelOuter[1] = 4; }\n";
    tessellation[1] = "#version 440 core\nlayout(isolines) in;\nout vec4 many[20];\nvoid main() { for (int k = 0; k < 20; k++) many[k] = vec4(k) / 20;\n"
        "    gl_Position = vec4(gl_TessCoord.xy * 2.2 - 1.1, 0, 1); }\n";
    glUseProgram(PROGRAM("#version 440 core\nvoid main() { }\n", NULL,
        "#version 440 core\nin vec4 many[20];\nout vec4 o;\nvoid main() { float sum = 0; for (int k = 0; k < 20; k++) sum += many[k].y; o = vec4(sum / 19, many[10].x, 0, 1); }\n"));
    tessellation[0] = tessellation[1] = NULL;
    glPatchParameteri(GL_PATCH_VERTICES, 2);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_PATCHES, 0, 2);
    NO_ERROR();
    pixel_is(128, 128, 0, 255, __LINE__);
    // An array of blocks, each captured in a buffer of its own.
    glUseProgram(PROGRAM("#version 440 core\nlayout(xfb_buffer = 1, xfb_offset = 4) out Block { float a; vec2 b; } blocks[2];\n"
        "void main() { for (int k = 0; k < 2; k++) { blocks[k].a = 10 * k + 1; blocks[k].b = vec2(10 * k + 2, gl_VertexID); } gl_Position = vec4(0, 0, 0, 1); }\n", NULL,
        "#version 440 core\nout vec4 o;\nvoid main() { o = vec4(1); }\n"));
    buffers[0] = buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, 1, 32, NULL);
    buffers[1] = buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, 2, 32, NULL);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 5, 2);
    glEndTransformFeedback();
    NO_ERROR();
    for (int k = 0; k < 2; k++) {
        glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[k]);
        const float *f = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 32, GL_MAP_READ_BIT);
        EXPECT(f && f[1] == 10 * k + 1 && f[2] == 10 * k + 2 && f[3] == 5 && f[5] == 10 * k + 1 && f[7] == 6);
        glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    }
    glDeleteBuffers(2, buffers);
}

// What does not compile, or link.
static void refusals(void) {
    static const char *const globals[] = {
        "layout(std140) uniform U { layout(offset = 6) float a; };",
        "layout(std140) uniform U { vec4 a; layout(offset = 8) float b; };",
        "layout(std140) uniform U { layout(align = 12) float a; };",
        "uniform U { layout(offset = 16) float a; };",
        "layout(std140) uniform U { layout(offset = -4) float a; };",
        "layout(component = 1) out float a;",
        "layout(location = 0, component = 3) out vec2 a;",
        "layout(location = 0, component = 4) out float a;",
        "layout(location = 0, component = 1) out mat2 a;",
        "layout(location = 0, component = 1) flat out double a;",
        "layout(location = 0, component = 0) out vec2 a; layout(location = 0, component = 1) out float b;",
        "layout(location = 0, component = 0) out float a; layout(location = 0, component = 1) flat out int b;",
        "layout(location = 0) out vec4 a; layout(location = 0, component = 3) out float b;",
        "layout(component = 1) uniform float a;",
        "layout(xfb_offset = 2) out float a;",
        "layout(xfb_offset = 4) out double a;",
        "layout(xfb_buffer = 4, xfb_offset = 0) out float a;",
        "layout(xfb_stride = 6) out;",
        "layout(xfb_buffer = 0, xfb_stride = 8) out; layout(xfb_buffer = 0, xfb_stride = 16) out;",
        "layout(xfb_offset = 0) in float a;",
        "layout(xfb_buffer = 1) out Block { layout(xfb_buffer = 2, xfb_offset = 0) float a; };",
        "layout(xfb_offset = 0) out vec2 a; layout(xfb_offset = 4) out float b;",
        "layout(xfb_stride = 8) out; layout(xfb_offset = 0) out vec3 a;",
    };
    char text[1024];
    for (int k = 0; k < (int)(sizeof globals / sizeof globals[0]); k++) {
        snprintf(text, sizeof text, "#version 440 core\n%s\nvoid main() { gl_Position = vec4(0); }\n", globals[k]);
        if (made_of(text, NULL, "#version 440 core\nvoid main() { }\n")) { fprintf(stderr, "accepted: %s\n", globals[k]); exit(1); }
    }
    // None of it is there in 4.30, but by the extension.
    EXPECT(!made_of("#version 430 core\nlayout(location = 0, component = 1) out float a;\nvoid main() { a = 1; gl_Position = vec4(0); }\n", NULL,
        "#version 430 core\nvoid main() { }\n"));
    PROGRAM("#version 430 core\n#extension GL_ARB_enhanced_layouts : require\nlayout(location = 0, component = 1) out float a;\nvoid main() { a = 1; gl_Position = vec4(0); }\n", NULL,
        "#version 430 core\nvoid main() { }\n");
    // A location past the stage's last, and two members in one.
    EXPECT(!made_of("#version 440 core\nlayout(location = 16) out vec4 a;\nvoid main() { a = gl_Position = vec4(1); }\n", NULL, NULL));
    EXPECT(!made_of("#version 440 core\nlayout(location = 2) out B { vec4 a[4]; layout(location = 3) vec4 b; };\nvoid main() { b = gl_Position = vec4(1); }\n", NULL, NULL));
    // A block whose members lie elsewhere in the other stage.
    EXPECT(!made_of("#version 440 core\nlayout(std140) uniform U { layout(offset = 16) float a; };\nvoid main() { gl_Position = vec4(a); }\n", NULL,
        "#version 440 core\nlayout(std140) uniform U { float a; };\nout vec4 o;\nvoid main() { o = vec4(a); }\n"));
    NO_ERROR();
}

int main(int argc, char **argv) {
    const char *target = getenv("TEZHIP_GL_TARGET");
    on_metal = !target || strcmp(target, "vulkan");
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 4, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, SIZE, SIZE);
    void (*const parts[])(void) = {offsets, components, captures, refusals, passing};
    for (int k = 0; k < (int)(sizeof parts / sizeof parts[0]); k++) if (argc < 2 || atoi(argv[1]) == k) parts[k]();
    eglTerminate(display);
    puts("gl_enhanced_layouts: ok");
    return 0;
}
