// Tezhip's transform feedback and rasterizer discard of ES 3.0 and GL 3.3 core. In an ES
// 3.0 context: varyings captured interleaved (an output the fragment stage reads, one it does
// not, gl_Position as the vertex stage wrote it, an integer), separately into ranges, and array elements; captures across
// passes, paused and resumed; two transform feedback objects taking turns; the primitives-written query; ES 3.0's
// overflow error; the link's checks and reflection; the state queries and the errors; rasterizer discard keeping draws
// and clears off the framebuffer while capturing. In a 3.3 core context: primitives generated with and without
// transform feedback, strips and loops captured as their primitives, and a capture that fills its buffer stopping there.
// Host Vulkan captures nothing (a recorded deviation): its run checks everything but the captured values.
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
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected 0x%x\n", __FILE__, __LINE__, e, (wanted)); exit(1); } } while (0)
#define W 16
#define H 16
#define GL_PRIMITIVES_GENERATED_ 0x8C87

static int metal;

static GLuint shader_of(GLenum stage, const char *text) {
    GLuint shader = glCreateShader(stage);
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    GLint compiled = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        fprintf(stderr, "compile: %s\n", log);
        exit(1);
    }
    return shader;
}

// A program of `vs` and `fs` capturing `names` in `mode`: 0 when its link fails.
static GLuint program_of(const char *vs, const char *fs, int count, const char *const *names, GLenum mode) {
    GLuint program = glCreateProgram();
    glAttachShader(program, shader_of(GL_VERTEX_SHADER, vs));
    glAttachShader(program, shader_of(GL_FRAGMENT_SHADER, fs));
    glBindAttribLocation(program, 0, "a");
    glTransformFeedbackVaryings(program, count, names, mode);
    NO_ERROR();
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    return linked ? program : 0;
}

static const char *es_vs =
    "#version 300 es\n"
    "in vec4 a;\n"
    "out vec4 v;\n"
    "out float f;\n"
    "flat out int n;\n"
    "out float arr[3];\n"
    "void main() {\n"
    "    v = a * 2.0;\n"
    "    f = a.x + 10.0;\n"
    "    n = gl_VertexID + 100;\n"
    "    arr[0] = 1.0; arr[1] = a.y; arr[2] = 3.0;\n"
    "    gl_PointSize = 1.0;\n"
    "    gl_Position = vec4(a.xy, 0.25, 1.0);\n"
    "}\n";
static const char *es_fs =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec4 v;\n"
    "out vec4 o;\n"
    "void main() { o = vec4(v.xy, 0.0, 1.0); }\n";

// Vertex k's attribute.
static void attribute(int k, float *a) {
    a[0] = 0.1f * (float)k - 0.4f;
    a[1] = 0.2f * (float)k - 0.5f;
    a[2] = (float)k;
    a[3] = 1.0f;
}

static int near(float x, float y) { return x - y < 1e-5f && y - x < 1e-5f; }

// Interleaved record of vertex k (v, f, gl_Position, n): 10 words.
static void check_record(const float *words, int k) {
    float a[4];
    attribute(k, a);
    int32_t n;
    memcpy(&n, &words[9], 4);
    if (!(near(words[0], 2 * a[0]) && near(words[1], 2 * a[1]) && near(words[2], 2 * a[2]) && near(words[3], 2) && near(words[4], a[0] + 10) &&
            near(words[5], a[0]) && near(words[6], a[1]) && near(words[7], 0.25f) && near(words[8], 1) && n == k + 100)) {
        fprintf(stderr, "record of vertex %d: %g %g %g %g | %g | %g %g %g %g | %d\n", k, words[0], words[1], words[2], words[3], words[4], words[5],
            words[6], words[7], words[8], n);
        exit(1);
    }
}

// Buffer `buffer`'s first `count` words, mapped for reading.
static void read_words(GLuint buffer, GLintptr offset, int count, float *out) {
    glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    const float *mapped = glMapBufferRange(GL_COPY_READ_BUFFER, offset, count * 4, GL_MAP_READ_BIT);
    EXPECT(mapped != NULL);
    memcpy(out, mapped, (size_t)count * 4);
    EXPECT(glUnmapBuffer(GL_COPY_READ_BUFFER));
    NO_ERROR();
}

// A buffer of `bytes` bytes of 0xff.
static GLuint feedback_buffer(int bytes) {
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
    unsigned char *junk = malloc((size_t)bytes);
    memset(junk, 0xff, (size_t)bytes);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, bytes, junk, GL_STATIC_READ);
    free(junk);
    return buffer;
}

static GLuint written_query;

static void begin_counting(void) { glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, written_query); }

static GLuint end_counting(void) {
    glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
    GLuint value = 0;
    glGetQueryObjectuiv(written_query, GL_QUERY_RESULT, &value);
    NO_ERROR();
    return value;
}

// Captures `names`, parts of structures and arrays, of 3 points `vs` draws: `count` words a vertex against
// `expected`(vertex, word).
static void structure_captures(const char *vs, const char *fs, int names_count, const char *const *names, int count, float (*expected)(int, int)) {
    GLuint program = program_of(vs, fs, names_count, names, GL_INTERLEAVED_ATTRIBS);
    EXPECT(program != 0);
    for (int k = 0; k < names_count; k++) {
        char name[64];
        glGetTransformFeedbackVarying(program, (GLuint)k, sizeof name, NULL, NULL, NULL, name);
        EXPECT(strcmp(name, names[k]) == 0);
    }
    GLuint buffer = feedback_buffer(3 * count * 4);
    glUseProgram(program);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 3);
    glEndTransformFeedback();
    NO_ERROR();
    if (!metal) return;
    float words[64];
    read_words(buffer, 0, 3 * count, words);
    for (int k = 0; k < 3; k++) {
        for (int w = 0; w < count; w++) {
            if (!near(words[k * count + w], expected(k, w))) {
                fprintf(stderr, "structure capture: vertex %d word %d is %g, not %g\n", k, w, words[k * count + w], expected(k, w));
                exit(1);
            }
        }
    }
}

static const char *es_member_vs =
    "#version 300 es\n"
    "in vec4 a;\n"
    "struct S { vec2 p; float q; vec3 r; };\n"
    "out S s;\n"
    "void main() { s.p = a.xy; s.q = float(gl_VertexID) + 7.0; s.r = vec3(1.0, 2.0, a.x); gl_PointSize = 1.0; gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }\n";
static const char *es_member_fs =
    "#version 300 es\nprecision highp float;\nstruct S { vec2 p; float q; vec3 r; };\nin S s;\nout vec4 o;\nvoid main() { o = vec4(s.p, 0.0, 1.0); }\n";
static float es_member(int k, int w) {      // s.r, s.q, s.p
    float a[4];
    attribute(k, a);
    const float record[6] = {1, 2, a[0], (float)k + 7, a[0], a[1]};
    return record[w];
}

static const char *core_member_vs =
    "#version 330 core\n"
    "in vec4 a;\n"
    "struct In { float pad; vec2 m[3]; };\n"
    "struct Out { vec4 first; In inside[2]; };\n"
    "out Out t[2];\n"
    "void main() {\n"
    "    for (int i = 0; i < 2; i++) {\n"
    "        t[i].first = vec4(float(i));\n"
    "        for (int j = 0; j < 2; j++) {\n"
    "            t[i].inside[j].pad = -1.0;\n"
    "            for (int l = 0; l < 3; l++) t[i].inside[j].m[l] = vec2(float(100 * i + 10 * j + l), a.x);\n"
    "        }\n"
    "    }\n"
    "    gl_Position = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "}\n";
static float core_member(int k, int w) {    // t[1].inside[0].m[2], t[0].inside[1].m (3 of vec2), t[1].first
    float a[4];
    attribute(k, a);
    const float record[12] = {102, a[0], 10, a[0], 11, a[0], 12, a[0], 1, 1, 1, 1};
    return record[w];
}

static void es3_phase(void) {
    // Twelve vertices' attributes.
    GLuint vao = 0, array = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &array);
    glBindBuffer(GL_ARRAY_BUFFER, array);
    float attributes[12 * 4];
    for (int k = 0; k < 12; k++) attribute(k, &attributes[4 * k]);
    glBufferData(GL_ARRAY_BUFFER, sizeof attributes, attributes, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);
    glGenQueries(1, &written_query);
    glViewport(0, 0, W, H);

    // The link: reflection.
    const char *interleaved[4] = {"v", "f", "gl_Position", "n"};
    GLuint program = program_of(es_vs, es_fs, 4, interleaved, GL_INTERLEAVED_ATTRIBS);
    EXPECT(program != 0);
    GLint value = 0;
    glGetProgramiv(program, GL_TRANSFORM_FEEDBACK_VARYINGS, &value);
    EXPECT(value == 4);
    glGetProgramiv(program, GL_TRANSFORM_FEEDBACK_VARYING_MAX_LENGTH, &value);
    EXPECT(value == 12);
    glGetProgramiv(program, GL_TRANSFORM_FEEDBACK_BUFFER_MODE, &value);
    EXPECT(value == GL_INTERLEAVED_ATTRIBS);
    char name[32];
    GLsizei length = 0, size = 0;
    GLenum type = 0;
    glGetTransformFeedbackVarying(program, 2, sizeof name, &length, &size, &type, name);
    EXPECT(length == 11 && strcmp(name, "gl_Position") == 0 && size == 1 && type == GL_FLOAT_VEC4);
    glGetTransformFeedbackVarying(program, 3, sizeof name, &length, &size, &type, name);
    EXPECT(strcmp(name, "n") == 0 && type == GL_INT);
    glGetTransformFeedbackVarying(program, 4, sizeof name, &length, &size, &type, name);
    ERROR_IS(GL_INVALID_VALUE);
    glUseProgram(program);

    // Interleaved: two triangles, 40 bytes a vertex.
    GLuint one = feedback_buffer(40 * 12);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, one);
    GLint binding = -1;
    glGetIntegeri_v(GL_TRANSFORM_FEEDBACK_BUFFER_BINDING, 0, &binding);
    EXPECT(binding == (GLint)one);
    begin_counting();
    glBeginTransformFeedback(GL_TRIANGLES);
    GLboolean flag = GL_FALSE;
    glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE, &flag);
    EXPECT(flag == GL_TRUE);
    // A masked clear (drawn as a quad of its own) captures nothing.
    glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    NO_ERROR();
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glEndTransformFeedback();
    NO_ERROR();
    EXPECT(end_counting() == 2);
    static float words[40 * 12];
    if (metal) {
        read_words(one, 0, 60, words);
        for (int k = 0; k < 6; k++) check_record(&words[10 * k], k);
        // Past the capture, the buffer as it was.
        read_words(one, 240, 1, words);
        EXPECT(words[0] != words[0]);
    }

    // Points across passes (a read ends one), paused and resumed: vertices 0 to 3 and 5.
    GLuint two = feedback_buffer(40 * 12);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, two);
    begin_counting();
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 2);
    uint32_t pixel = 0;
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
    glDrawArrays(GL_POINTS, 2, 2);
    glPauseTransformFeedback();
    glGetBooleanv(GL_TRANSFORM_FEEDBACK_PAUSED, &flag);
    EXPECT(flag == GL_TRUE);
    glDrawArrays(GL_LINES, 4, 2);
    glDrawArrays(GL_POINTS, 4, 1);
    glResumeTransformFeedback();
    glDrawArrays(GL_POINTS, 5, 1);
    glEndTransformFeedback();
    NO_ERROR();
    EXPECT(end_counting() == 5);
    if (metal) {
        read_words(two, 0, 50, words);
        const int captured[5] = {0, 1, 2, 3, 5};
        for (int k = 0; k < 5; k++) check_record(&words[10 * k], captured[k]);
    }

    // Two objects taking turns: the first captures vertices 0-2, pauses; the second 3-5; the first, resumed, 6-8.
    GLuint objects[2];
    glGenTransformFeedbacks(2, objects);
    EXPECT(!glIsTransformFeedback(objects[0]));
    GLuint first = feedback_buffer(40 * 6), second = feedback_buffer(40 * 3);
    glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, objects[0]);
    EXPECT(glIsTransformFeedback(objects[0]));
    glGetIntegerv(GL_TRANSFORM_FEEDBACK_BINDING, &value);
    EXPECT(value == (GLint)objects[0]);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, first);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glPauseTransformFeedback();
    glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, objects[1]);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, second);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_TRIANGLES, 3, 3);
    glEndTransformFeedback();
    glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, objects[0]);
    glResumeTransformFeedback();
    glDrawArrays(GL_TRIANGLES, 6, 3);
    glEndTransformFeedback();
    NO_ERROR();
    glGetIntegeri_v(GL_TRANSFORM_FEEDBACK_BUFFER_BINDING, 0, &binding);
    EXPECT(binding == (GLint)first);
    if (metal) {
        read_words(first, 0, 60, words);
        for (int k = 0; k < 3; k++) check_record(&words[10 * k], k);
        for (int k = 0; k < 3; k++) check_record(&words[30 + 10 * k], 6 + k);
        read_words(second, 0, 30, words);
        for (int k = 0; k < 3; k++) check_record(&words[10 * k], 3 + k);
    }
    glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, 0);
    glDeleteTransformFeedbacks(2, objects);
    NO_ERROR();

    // ES 3.0's overflow: a buffer of three vertices refuses a draw of six, and takes one of three.
    GLuint small = feedback_buffer(40 * 3);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, small);
    begin_counting();
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    ERROR_IS(GL_INVALID_OPERATION);
    glDrawArrays(GL_TRIANGLES, 6, 3);
    NO_ERROR();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ERROR_IS(GL_INVALID_OPERATION);
    glEndTransformFeedback();
    EXPECT(end_counting() == 1);
    if (metal) {
        read_words(small, 0, 30, words);
        for (int k = 0; k < 3; k++) check_record(&words[10 * k], 6 + k);
    }

    // Separate: f to buffer 0, v to buffer 1 from byte 16, gl_PointSize to buffer 2; points 0 to 3.
    const char *separate[3] = {"f", "v", "gl_PointSize"};
    GLuint apart = program_of(es_vs, es_fs, 3, separate, GL_SEPARATE_ATTRIBS);
    EXPECT(apart != 0);
    glGetProgramiv(apart, GL_TRANSFORM_FEEDBACK_BUFFER_MODE, &value);
    EXPECT(value == GL_SEPARATE_ATTRIBS);
    glUseProgram(apart);
    GLuint fs_buffer = feedback_buffer(16), vs_buffer = feedback_buffer(16 + 64), sizes = feedback_buffer(16);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, fs_buffer);
    glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 1, vs_buffer, 16, 64);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 2, sizes);
    GLint64 wide = 0;
    glGetInteger64i_v(GL_TRANSFORM_FEEDBACK_BUFFER_START, 1, &wide);
    EXPECT(wide == 16);
    glGetInteger64i_v(GL_TRANSFORM_FEEDBACK_BUFFER_SIZE, 1, &wide);
    EXPECT(wide == 64);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 4);
    glEndTransformFeedback();
    NO_ERROR();
    if (metal) {
        float a[4];
        read_words(fs_buffer, 0, 4, words);
        for (int k = 0; k < 4; k++) { attribute(k, a); EXPECT(near(words[k], a[0] + 10)); }
        read_words(vs_buffer, 0, 20, words);
        EXPECT(words[0] != words[0]);
        for (int k = 0; k < 4; k++) { attribute(k, a); for (int i = 0; i < 4; i++) EXPECT(near(words[4 + 4 * k + i], 2 * a[i])); }
        read_words(sizes, 0, 4, words);
        for (int k = 0; k < 4; k++) EXPECT(near(words[k], 1));
    }

    // Array elements: arr[1] and the whole of arr, interleaved.
    const char *elements[2] = {"arr[1]", "arr"};
    GLuint arrays = program_of(es_vs, es_fs, 2, elements, GL_INTERLEAVED_ATTRIBS);
    EXPECT(arrays == 0);
    const char *element[2] = {"arr[1]", "f"};
    arrays = program_of(es_vs, es_fs, 2, element, GL_INTERLEAVED_ATTRIBS);
    EXPECT(arrays != 0);
    glGetTransformFeedbackVarying(arrays, 0, sizeof name, &length, &size, &type, name);
    EXPECT(strcmp(name, "arr[1]") == 0 && size == 1 && type == GL_FLOAT);
    const char *whole[1] = {"arr"};
    GLuint all = program_of(es_vs, es_fs, 1, whole, GL_INTERLEAVED_ATTRIBS);
    EXPECT(all != 0);
    glGetTransformFeedbackVarying(all, 0, sizeof name, &length, &size, &type, name);
    EXPECT(strcmp(name, "arr") == 0 && size == 3 && type == GL_FLOAT);
    glUseProgram(arrays);
    GLuint pairs = feedback_buffer(8 * 3);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, pairs);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_TRIANGLES, 3, 3);
    glEndTransformFeedback();
    glUseProgram(all);
    GLuint triples = feedback_buffer(12 * 3);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, triples);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEndTransformFeedback();
    NO_ERROR();
    if (metal) {
        float a[4];
        read_words(pairs, 0, 6, words);
        for (int k = 0; k < 3; k++) { attribute(3 + k, a); EXPECT(near(words[2 * k], a[1]) && near(words[2 * k + 1], a[0] + 10)); }
        read_words(triples, 0, 9, words);
        for (int k = 0; k < 3; k++) { attribute(k, a); EXPECT(near(words[3 * k], 1) && near(words[3 * k + 1], a[1]) && near(words[3 * k + 2], 3)); }
    }

    // Links that fail: a name no output has, an element of a scalar, a name twice, too many components interleaved.
    const char *unknown[1] = {"nope"};
    EXPECT(program_of(es_vs, es_fs, 1, unknown, GL_INTERLEAVED_ATTRIBS) == 0);
    const char *scalar[1] = {"f[0]"};
    EXPECT(program_of(es_vs, es_fs, 1, scalar, GL_INTERLEAVED_ATTRIBS) == 0);
    const char *twice[2] = {"v", "v"};
    EXPECT(program_of(es_vs, es_fs, 2, twice, GL_INTERLEAVED_ATTRIBS) == 0);
    const char *past[1] = {"arr[3]"};
    EXPECT(program_of(es_vs, es_fs, 1, past, GL_INTERLEAVED_ATTRIBS) == 0);
    const char *many_vs =
        "#version 300 es\nin vec4 a;\nout vec4 big[17];\nvoid main() { for (int i = 0; i < 17; i++) big[i] = a; gl_Position = a; }\n";
    const char *many[1] = {"big"};
    EXPECT(program_of(many_vs, es_fs, 1, many, GL_INTERLEAVED_ATTRIBS) == 0);
    glTransformFeedbackVaryings(program, 1, many, 0x1234);
    ERROR_IS(GL_INVALID_ENUM);
    const char *five[5] = {"v", "f", "n", "gl_Position", "gl_PointSize"};
    glTransformFeedbackVaryings(program, 5, five, GL_SEPARATE_ATTRIBS);
    ERROR_IS(GL_INVALID_VALUE);

    glUseProgram(program);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, one);
    glBeginTransformFeedback(GL_LINE_STRIP);
    ERROR_IS(GL_INVALID_ENUM);
    glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 4, one, 0, 16);
    ERROR_IS(GL_INVALID_VALUE);
    glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, one, 2, 16);
    ERROR_IS(GL_INVALID_VALUE);
    glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, one, 0, 6);
    ERROR_IS(GL_INVALID_VALUE);
    glPauseTransformFeedback();
    ERROR_IS(GL_INVALID_OPERATION);
    glEndTransformFeedback();
    ERROR_IS(GL_INVALID_OPERATION);
    glBeginTransformFeedback(GL_TRIANGLES);
    NO_ERROR();
    glBeginTransformFeedback(GL_TRIANGLES);
    ERROR_IS(GL_INVALID_OPERATION);
    glResumeTransformFeedback();
    ERROR_IS(GL_INVALID_OPERATION);
    glDrawArrays(GL_POINTS, 0, 3);
    ERROR_IS(GL_INVALID_OPERATION);
    const GLushort indices[3] = {0, 1, 2};
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, indices);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, two);
    ERROR_IS(GL_INVALID_OPERATION);
    glUseProgram(apart);
    ERROR_IS(GL_INVALID_OPERATION);
    glLinkProgram(program);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glPauseTransformFeedback();
    glLinkProgram(program);
    ERROR_IS(GL_INVALID_OPERATION);
    glEndTransformFeedback();
    NO_ERROR();
    // A program without captures does not begin, nor without its buffer bound.
    const char *none[1] = {"v"};
    GLuint bare = program_of(es_vs, es_fs, 0, none, GL_INTERLEAVED_ATTRIBS);
    EXPECT(bare != 0);
    glUseProgram(bare);
    glBeginTransformFeedback(GL_TRIANGLES);
    ERROR_IS(GL_INVALID_OPERATION);
    glUseProgram(apart);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 2, 0);
    glBeginTransformFeedback(GL_POINTS);
    ERROR_IS(GL_INVALID_OPERATION);
    GLuint active_object = 0;
    glGenTransformFeedbacks(1, &active_object);
    glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, active_object);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, one);
    glUseProgram(program);
    glBeginTransformFeedback(GL_POINTS);
    glDeleteTransformFeedbacks(1, &active_object);
    ERROR_IS(GL_INVALID_OPERATION);
    glEndTransformFeedback();
    glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, 0);
    glDeleteTransformFeedbacks(1, &active_object);
    NO_ERROR();
    glGetIntegerv(GL_MAX_TRANSFORM_FEEDBACK_INTERLEAVED_COMPONENTS, &value);
    EXPECT(value == 64);
    glGetIntegerv(GL_MAX_TRANSFORM_FEEDBACK_SEPARATE_ATTRIBS, &value);
    EXPECT(value == 4);
    glGetIntegerv(GL_MAX_TRANSFORM_FEEDBACK_SEPARATE_COMPONENTS, &value);
    EXPECT(value == 4);

    // Rasterizer discard: the framebuffer red, a capturing draw and a green clear leave it so.
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_RASTERIZER_DISCARD);
    EXPECT(glIsEnabled(GL_RASTERIZER_DISCARD));
    GLuint discarded = feedback_buffer(40 * 6);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, discarded);
    begin_counting();
    glBeginTransformFeedback(GL_TRIANGLES);
    const float corners[4 * 6] = {-1, -1, 0, 1, 1, -1, 0, 1, -1, 1, 0, 1, -1, 1, 0, 1, 1, -1, 0, 1, 1, 1, 0, 1};
    GLuint quad = 0;
    glGenBuffers(1, &quad);
    glBindBuffer(GL_ARRAY_BUFFER, quad);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, 0);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glEndTransformFeedback();
    EXPECT(end_counting() == 2);
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_RASTERIZER_DISCARD);
    glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
    NO_ERROR();
    EXPECT(pixel == 0xff0000ffu);
    if (metal) {
        read_words(discarded, 0, 60, words);
        // v = a * 2 of the quad's corners.
        for (int k = 0; k < 6; k++) EXPECT(near(words[10 * k], 2 * corners[4 * k]) && near(words[10 * k + 1], 2 * corners[4 * k + 1]));
    }
    // Drawn without discard: the quad's color (v.xy of its center's fragments, positive there).
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glReadPixels(W - 1, H - 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
    NO_ERROR();
    EXPECT((pixel & 0xff) > 0xc0);

    // Members of a structure; a structure whole, a member it has not, and a member twice do not link.
    glBindBuffer(GL_ARRAY_BUFFER, array);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, 0);
    const char *members[3] = {"s.r", "s.q", "s.p"};
    structure_captures(es_member_vs, es_member_fs, 3, members, 6, es_member);
    const char *refused[5][2] = {{"s", "s.p"}, {"s.z", "s.p"}, {"s.p", "s.p"}, {"s.p.x", "s.q"}, {"s.", "s.q"}};
    for (int k = 0; k < 5; k++) EXPECT(program_of(es_member_vs, es_member_fs, 2, refused[k], GL_INTERLEAVED_ATTRIBS) == 0);
}

static const char *core_vs =
    "#version 330 core\n"
    "in vec4 a;\n"
    "flat out int n;\n"
    "void main() { n = gl_VertexID; gl_Position = vec4(a.xy, 0.0, 1.0); }\n";
static const char *core_fs =
    "#version 330 core\n"
    "out vec4 o;\n"
    "void main() { o = vec4(1.0); }\n";

static void core_phase(void) {
    GLuint vao = 0, array = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &array);
    glBindBuffer(GL_ARRAY_BUFFER, array);
    float attributes[12 * 4];
    for (int k = 0; k < 12; k++) attribute(k, &attributes[4 * k]);
    glBufferData(GL_ARRAY_BUFFER, sizeof attributes, attributes, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);
    const char *ids[1] = {"n"};
    GLuint program = program_of(core_vs, core_fs, 1, ids, GL_INTERLEAVED_ATTRIBS);
    EXPECT(program != 0);
    glUseProgram(program);
    GLuint queries[2];
    glGenQueries(2, queries);

    // Parts of nested structures and arrays; an array and an element of it do not link.
    const char *parts[3] = {"t[1].inside[0].m[2]", "t[0].inside[1].m", "t[1].first"};
    structure_captures(core_member_vs, core_fs, 3, parts, 12, core_member);
    const char *overlapping[2] = {"t[0].inside[1].m", "t[0].inside[1].m[0]"};
    EXPECT(program_of(core_member_vs, core_fs, 2, overlapping, GL_INTERLEAVED_ATTRIBS) == 0);
    const char *malformed[4] = {"t[0]first", "t[2].first", "t[0].inside[1]", "t[0].inside[].pad"};
    for (int k = 0; k < 4; k++) EXPECT(program_of(core_member_vs, core_fs, 1, &malformed[k], GL_INTERLEAVED_ATTRIBS) == 0);
    glUseProgram(program);

    // Primitives generated without transform feedback: a strip of 6 (4 triangles), twice over.
    glBeginQuery(GL_PRIMITIVES_GENERATED_, queries[0]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 6, 2);
    glEndQuery(GL_PRIMITIVES_GENERATED_);
    GLuint value = 0;
    glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &value);
    NO_ERROR();
    EXPECT(value == 8);

    // A strip of 5 captured as 3 triangles, a loop of 3 as 3 lines (begun again), each triangle and line its strip's or
    // loop's vertices.
    GLuint buffer = feedback_buffer(4 * 9);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
    glBeginQuery(GL_PRIMITIVES_GENERATED_, queries[0]);
    glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, queries[1]);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 5);
    glDrawArrays(GL_LINES, 0, 2);
    ERROR_IS(GL_INVALID_OPERATION);
    glEndTransformFeedback();
    glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
    glEndQuery(GL_PRIMITIVES_GENERATED_);
    GLuint generated = 0, written = 0;
    glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &generated);
    glGetQueryObjectuiv(queries[1], GL_QUERY_RESULT, &written);
    NO_ERROR();
    EXPECT(generated == 3 && written == 3);
    int32_t words[9];
    if (metal) {
        glBindBuffer(GL_COPY_READ_BUFFER, buffer);
        const int32_t *mapped = glMapBufferRange(GL_COPY_READ_BUFFER, 0, sizeof words, GL_MAP_READ_BIT);
        EXPECT(mapped != NULL);
        memcpy(words, mapped, sizeof words);
        glUnmapBuffer(GL_COPY_READ_BUFFER);
        for (int t = 0; t < 3; t++) {
            // An odd triangle's first two are swapped (GL 4.5, table 10.1).
            const int odd = t & 1;
            if (words[3 * t] != t + odd || words[3 * t + 1] != t + 1 - odd || words[3 * t + 2] != t + 2) { fprintf(stderr, "triangle %d of the strip: %d %d %d\n", t, words[3 * t], words[3 * t + 1], words[3 * t + 2]); exit(1); }
        }
    }
    GLuint lines = feedback_buffer(4 * 6);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, lines);
    glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, queries[1]);
    glBeginTransformFeedback(GL_LINES);
    glDrawArrays(GL_LINE_LOOP, 0, 3);
    glEndTransformFeedback();
    glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
    glGetQueryObjectuiv(queries[1], GL_QUERY_RESULT, &written);
    NO_ERROR();
    EXPECT(written == 3);
    if (metal) {
        glBindBuffer(GL_COPY_READ_BUFFER, lines);
        const int32_t *mapped = glMapBufferRange(GL_COPY_READ_BUFFER, 0, 24, GL_MAP_READ_BIT);
        EXPECT(mapped != NULL);
        const int32_t expected[6] = {0, 1, 1, 2, 2, 0};
        for (int k = 0; k < 6; k++) EXPECT(mapped[k] == expected[k]);
        glUnmapBuffer(GL_COPY_READ_BUFFER);
    }

    // A buffer of two triangles fills: of four drawn, two written, no error.
    GLuint full = feedback_buffer(4 * 6);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, full);
    glBeginQuery(GL_PRIMITIVES_GENERATED_, queries[0]);
    glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, queries[1]);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_TRIANGLES, 0, 9);
    glDrawArrays(GL_TRIANGLES, 9, 3);
    glEndTransformFeedback();
    glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
    glEndQuery(GL_PRIMITIVES_GENERATED_);
    glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &generated);
    glGetQueryObjectuiv(queries[1], GL_QUERY_RESULT, &written);
    NO_ERROR();
    EXPECT(generated == 4 && written == 2);
    if (metal) {
        glBindBuffer(GL_COPY_READ_BUFFER, full);
        const int32_t *mapped = glMapBufferRange(GL_COPY_READ_BUFFER, 0, 24, GL_MAP_READ_BIT);
        EXPECT(mapped != NULL);
        for (int k = 0; k < 6; k++) EXPECT(mapped[k] == k);
        glUnmapBuffer(GL_COPY_READ_BUFFER);
    }
    // Indexed draws capture in core.
    GLuint indexed = feedback_buffer(4 * 3);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, indexed);
    glBeginTransformFeedback(GL_TRIANGLES);
    GLuint elements = 0;
    glGenBuffers(1, &elements);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, elements);
    const GLushort order[3] = {7, 4, 9};
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof order, order, GL_STATIC_DRAW);
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, 0);
    glEndTransformFeedback();
    NO_ERROR();
    if (metal) {
        glBindBuffer(GL_COPY_READ_BUFFER, indexed);
        const int32_t *mapped = glMapBufferRange(GL_COPY_READ_BUFFER, 0, 12, GL_MAP_READ_BIT);
        EXPECT(mapped != NULL && mapped[0] == 7 && mapped[1] == 4 && mapped[2] == 9);
        glUnmapBuffer(GL_COPY_READ_BUFFER);
    }
}

int main(void) {
    const char *target = getenv("TEZHIP_GL_TARGET");
    metal = !(target && strcmp(target, "vulkan") == 0);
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
    es3_phase();

    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
    core_phase();

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_feedback: ok");
    return 0;
}
