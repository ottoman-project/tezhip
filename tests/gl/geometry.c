// Tezhip's geometry programs of GL 3.3 core: in a core context, a
// program of a vertex, a geometry and a fragment shader expanding points to quads (two points, a uniform's size), its
// queries; a lines-with-adjacency program drawing a quad at each primitive's second vertex; a triangles program passing
// its primitives through (culled back faces, the second primitive yellow by gl_PrimitiveIDIn) drawing a strip, a fan and
// an indexed draw of two instances; a lines program drawing a quad at each line's start for a loop and a strip; draws of
// another mode refused, adjacency modes without a geometry program drawn as their own vertices; a flat
// varying of emitted triangles from their last vertex, then (glProvokingVertex) their first; emitted points of the
// geometry stage's gl_PointSize; line mode drawing emitted triangles' edges.
// Layered attachments (glFramebufferTexture, both targets): a 2D array's three layers, a cube's six faces and a 3D
// texture's four slices cleared whole, scissored and (Metal; host Vulkan clears layer 0 alone, a recorded deviation)
// through a color mask; reads of layer 0; GL_FRAMEBUFFER_ATTACHMENT_LAYERED; layered and other attachments together
// incomplete. On Metal, a geometry stage's gl_Layer putting each point's quad in its own layer. On host Vulkan (MoltenVK has no geometry stage) the link fails, its
// log saying why. An ES 3.0 context refuses adjacency modes.
#define EGL_EGLEXT_PROTOTYPES 1
#include <math.h>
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
#define GL_GEOMETRY_SHADER_ 0x8DD9
#define GL_GEOMETRY_VERTICES_OUT_ 0x8916
#define GL_GEOMETRY_INPUT_TYPE_ 0x8917
#define GL_GEOMETRY_OUTPUT_TYPE_ 0x8918
#define GL_LINES_ADJACENCY_ 0x000A
#define GL_TRIANGLES_ADJACENCY_ 0x000C
#define GL_TRIANGLE_STRIP_ADJACENCY_ 0x000D
#define GL_PRIMITIVE_RESTART_ 0x8F9D
typedef void (*PrimitiveRestartIndex)(GLuint);
static void flat_adjacency_phase(void);
#define GL_FIRST_VERTEX_CONVENTION_ 0x8E4D
#define GL_LINE_ 0x1B01
#define GL_FILL_ 0x1B02
typedef void (*ProvokingVertex)(GLenum);
typedef void (*PolygonMode)(GLenum, GLenum);
typedef void (*FramebufferTexture)(GLenum, GLenum, GLuint, GLint);
#define GL_PRIMITIVES_GENERATED_ 0x8C87
#define GL_FRAMEBUFFER_ATTACHMENT_LAYERED_ 0x8DA7
#define GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS_ 0x8DA8

static int metal;

static GLuint shader_of(GLenum stage, const char *text) {
    GLuint shader = glCreateShader(stage);
    EXPECT(shader != 0);
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    GLint compiled = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) { char log[1024]; glGetShaderInfoLog(shader, sizeof log, NULL, log); fprintf(stderr, "compile: %s\n", log); exit(1); }
    return shader;
}

// A program of the three stages; 0 when the link fails (its log in `log`).
static GLuint program_of(const char *vs, const char *gs, const char *fs, char *log, int size) {
    GLuint program = glCreateProgram();
    glAttachShader(program, shader_of(GL_VERTEX_SHADER, vs));
    if (gs) glAttachShader(program, shader_of(GL_GEOMETRY_SHADER_, gs));
    glAttachShader(program, shader_of(GL_FRAGMENT_SHADER, fs));
    glBindAttribLocation(program, 0, "corner");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (log) glGetProgramInfoLog(program, size, NULL, log);
    return linked ? program : 0;
}

static uint32_t pixel_at(int x, int y) {
    uint32_t pixel = 0;
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
    return pixel;
}

static const char *vs_text =
    "#version 330 core\nin vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0); }\n";
static const char *quads_gs =
    "#version 330 core\n"
    "layout(points) in;\n"
    "layout(triangle_strip, max_vertices = 4) out;\n"
    "uniform float half_size;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    vec4 c = gl_in[0].gl_Position;\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "        gl_Position = c + vec4((i & 1) == 0 ? -half_size : half_size, (i & 2) == 0 ? -half_size : half_size, 0.0, 0.0);\n"
    "        color = vec4(1.0, 0.0, 0.0, 1.0);\n"
    "        EmitVertex();\n"
    "    }\n"
    "    EndPrimitive();\n"
    "}\n";
static const char *adjacency_gs =
    "#version 330 core\n"
    "layout(lines_adjacency) in;\n"
    "layout(triangle_strip, max_vertices = 4) out;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    vec4 c = gl_in[1].gl_Position;\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "        gl_Position = c + vec4((i & 1) == 0 ? -0.125 : 0.125, (i & 2) == 0 ? -0.125 : 0.125, 0.0, 0.0);\n"
    "        color = vec4(0.0, 1.0, 0.0, 1.0);\n"
    "        EmitVertex();\n"
    "    }\n"
    "}\n";
static const char *triangles_vs =
    "#version 330 core\nin vec2 corner;\nuniform vec2 shift;\n"
    "void main() { gl_Position = vec4(corner + shift * float(gl_InstanceID), 0.0, 1.0); }\n";
static const char *triangles_gs =
    "#version 330 core\n"
    "layout(triangles) in;\n"
    "layout(triangle_strip, max_vertices = 3) out;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    for (int i = 0; i < 3; i++) {\n"
    "        gl_Position = gl_in[i].gl_Position;\n"
    "        color = vec4(1.0, gl_PrimitiveIDIn == 1 ? 1.0 : 0.0, 0.0, 1.0);\n"
    "        EmitVertex();\n"
    "    }\n"
    "}\n";
static const char *lines_gs =
    "#version 330 core\n"
    "layout(lines) in;\n"
    "layout(triangle_strip, max_vertices = 4) out;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    vec4 c = gl_in[0].gl_Position;\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "        gl_Position = c + vec4((i & 1) == 0 ? -0.125 : 0.125, (i & 2) == 0 ? -0.125 : 0.125, 0.0, 0.0);\n"
    "        color = vec4(0.0, 0.0, 1.0, 1.0);\n"
    "        EmitVertex();\n"
    "    }\n"
    "}\n";
static const char *flat_gs =
    "#version 330 core\n"
    "layout(points) in;\n"
    "layout(triangle_strip, max_vertices = 4) out;\n"
    "flat out vec4 color;\n"
    "const vec4 palette[4] = vec4[4](vec4(1, 0, 0, 1), vec4(0, 1, 0, 1), vec4(0, 0, 1, 1), vec4(1, 1, 1, 1));\n"
    "void main() {\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "        gl_Position = gl_in[0].gl_Position + vec4((i & 1) == 0 ? -1.0 : 1.0, (i & 2) == 0 ? -1.0 : 1.0, 0.0, 0.0);\n"
    "        color = palette[i];\n"
    "        EmitVertex();\n"
    "    }\n"
    "}\n";
static const char *flat_fs =
    "#version 330 core\nflat in vec4 color;\nout vec4 o;\nvoid main() { o = color; }\n";
static const char *points_gs =
    "#version 330 core\n"
    "layout(points) in;\n"
    "layout(points, max_vertices = 2) out;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    for (int i = 0; i < 2; i++) {\n"
    "        gl_Position = gl_in[0].gl_Position + vec4(i == 0 ? -0.5 : 0.5, 0.0, 0.0, 0.0);\n"
    "        gl_PointSize = 4.0;\n"
    "        color = vec4(1.0, 0.0, 1.0, 1.0);\n"
    "        EmitVertex();\n"
    "    }\n"
    "}\n";
static const char *sampling_gs =
    "#version 330 core\n"
    "layout(points) in;\n"
    "layout(triangle_strip, max_vertices = 4) out;\n"
    "uniform sampler2D tint;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "        gl_Position = vec4((i & 1) == 0 ? -1.0 : 1.0, (i & 2) == 0 ? -1.0 : 1.0, 0.0, 1.0);\n"
    "        color = texelFetch(tint, ivec2(1, 0), 0);\n"
    "        EmitVertex();\n"
    "    }\n"
    "}\n";
static const char *blocks_gs =
    "#version 330 core\n"
    "layout(points) in;\n"
    "layout(triangle_strip, max_vertices = 4) out;\n"
    "layout(std140) uniform First { vec4 first; };\n"
    "layout(std140) uniform Second { vec4 second; };\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "        gl_Position = vec4((i & 1) == 0 ? -1.0 : 1.0, (i & 2) == 0 ? -1.0 : 1.0, 0.0, 1.0);\n"
    "        color = first + second;\n"
    "        EmitVertex();\n"
    "    }\n"
    "}\n";
static const char *block_gs =
    "#version 330 core\n"
    "layout(points) in;\n"
    "layout(triangle_strip, max_vertices = 4) out;\n"
    "layout(std140) uniform First { vec4 first; };\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "        gl_Position = vec4((i & 1) == 0 ? -1.0 : 1.0, (i & 2) == 0 ? -1.0 : 1.0, 0.0, 1.0);\n"
    "        color = first;\n"
    "        EmitVertex();\n"
    "    }\n"
    "}\n";
static const char *fs_text =
    "#version 330 core\nin vec4 color;\nout vec4 o;\nvoid main() { o = color; }\n";

static const char *emitting_gs =
    "#version 330 core\n"
    "layout(points) in;\n"
    "layout(points, max_vertices = 2) out;\n"
    "out float value;\n"
    "void main() {\n"
    "    for (int i = 0; i < 2; i++) {\n"
    "        gl_Position = gl_in[0].gl_Position + vec4(float(i), 0.0, 0.0, 0.0);\n"
    "        value = float(gl_PrimitiveIDIn * 10 + i);\n"
    "        EmitVertex();\n"
    "    }\n"
    "}\n";
static const char *value_fs =
    "#version 330 core\nin float value;\nout vec4 o;\nvoid main() { o = vec4(value); }\n";

// A program of the three stages capturing `count` varyings interleaved; 0 when its link fails.
static GLuint capturing_program(const char *gs, const char *fs, const char **varyings, int count) {
    GLuint program = glCreateProgram();
    glAttachShader(program, shader_of(GL_VERTEX_SHADER, vs_text));
    glAttachShader(program, shader_of(GL_GEOMETRY_SHADER_, gs));
    glAttachShader(program, shader_of(GL_FRAGMENT_SHADER, fs));
    glBindAttribLocation(program, 0, "corner");
    glTransformFeedbackVaryings(program, count, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) { char log[1024]; glGetProgramInfoLog(program, sizeof log, NULL, log); fprintf(stderr, "link: %s\n", log); }
    return linked ? program : 0;
}

static void read_floats(GLuint buffer, float *out, int count) {
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
    const float *mapped = (const float *)glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, count * 4, GL_MAP_READ_BIT);
    EXPECT(mapped != NULL);
    memcpy(out, mapped, count * 4);
    glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
}

// A geometry program's captures (Metal): what its geometry stage emits, two points a point, `value` and gl_Position (before
// the depth remap); a second session (after a pause and another draw) appending after the first's; a buffer too small
// keeping what fits; the transform feedback mode against the emitted kind; a quad's strip captured as two triangles.
static void capture_phase(void) {
    const char *names[2] = {"value", "gl_Position"};
    GLuint program = capturing_program(emitting_gs, value_fs, names, 2);
    EXPECT(program != 0);
    static const float points[6] = {-0.5f, -0.5f, 0.0f, 0.25f, 0.5f, 0.5f};
    glBufferData(GL_ARRAY_BUFFER, sizeof points, points, GL_STATIC_DRAW);
    GLuint buffers[2] = {0, 0};
    glGenBuffers(2, buffers);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[0]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 1024, NULL, GL_DYNAMIC_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[0]);
    glUseProgram(program);
    glBeginTransformFeedback(GL_POINTS);
    NO_ERROR();
    glDrawArrays(GL_POINTS, 0, 3);
    NO_ERROR();
    // Another kind than the emitted one: refused.
    glEndTransformFeedback();
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_POINTS, 0, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    glEndTransformFeedback();
    NO_ERROR();
    float got[64];
    read_floats(buffers[0], got, 30);
    // Each record: value, then gl_Position (x, y, z, w).
    for (int p = 0; p < 3; p++) {
        for (int i = 0; i < 2; i++) {
            const float *r = got + 5 * (2 * p + i);
            EXPECT(r[0] == (float)(p * 10 + i));
            EXPECT(r[1] == points[2 * p] + (float)i && r[2] == points[2 * p + 1] && r[3] == 0.0f && r[4] == 1.0f);
        }
    }

    // Two sessions: the first point's records, a pause (the pass ended by a read), then the last point's after them.
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[0]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 1024, NULL, GL_DYNAMIC_READ);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 1);
    glPauseTransformFeedback();
    (void)pixel_at(0, 0);
    glResumeTransformFeedback();
    glDrawArrays(GL_POINTS, 2, 1);
    glEndTransformFeedback();
    NO_ERROR();
    read_floats(buffers[0], got, 20);
    EXPECT(got[0] == 0.0f && got[5] == 1.0f && got[10] == 0.0f && got[15] == 1.0f);
    EXPECT(got[1] == -0.5f && got[11] == 0.5f && got[16] == 1.5f);

    // A buffer of three records: the first three emitted vertices.
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    static const float marks[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof marks, marks, GL_DYNAMIC_READ);
    glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1], 0, 60);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 3);
    glEndTransformFeedback();
    NO_ERROR();
    read_floats(buffers[1], got, 16);
    EXPECT(got[0] == 0.0f && got[5] == 1.0f && got[10] == 10.0f && got[15] == -1.0f);

    // A strip of four emitted vertices a point, captured as its two triangles.
    const char *color[1] = {"color"};
    GLuint strips = capturing_program(quads_gs, fs_text, color, 1);
    EXPECT(strips != 0);
    glUseProgram(strips);
    glUniform1f(glGetUniformLocation(strips, "half_size"), 0.25f);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[0]);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[0]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 1024, NULL, GL_DYNAMIC_READ);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_POINTS, 0, 2);
    glEndTransformFeedback();
    NO_ERROR();
    read_floats(buffers[0], got, 48);
    // 12 vertices of red (1, 0, 0, 1).
    for (int v = 0; v < 12; v++) EXPECT(got[4 * v] == 1.0f && got[4 * v + 1] == 0.0f && got[4 * v + 3] == 1.0f);
    // The strip's triangles as GL records them, (0, 1, 2) and (2, 1, 3): an odd one's first two swapped (as KHR-GL33's
    // transform_feedback.geometry checks).
    static const char *indexed_gs =
        "#version 330 core\nlayout(points) in;\nlayout(triangle_strip, max_vertices = 4) out;\nout float value;\n"
        "void main() { for (int i = 0; i < 4; i++) { value = float(i); gl_Position = gl_in[0].gl_Position + 0.1 * vec4(float(i & 1), float(i >> 1), 0.0, 0.0); EmitVertex(); } }\n";
    const char *value_name[1] = {"value"};
    GLuint indexed = capturing_program(indexed_gs, value_fs, value_name, 1);
    EXPECT(indexed != 0);
    glUseProgram(indexed);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[0]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 1024, NULL, GL_DYNAMIC_READ);
    glBeginTransformFeedback(GL_TRIANGLES);
    glDrawArrays(GL_POINTS, 0, 1);
    glEndTransformFeedback();
    NO_ERROR();
    read_floats(buffers[0], got, 6);
    EXPECT(got[0] == 0.0f && got[1] == 1.0f && got[2] == 2.0f && got[3] == 2.0f && got[4] == 1.0f && got[5] == 3.0f);

    // Primitive queries: what geometry stages emit, counted by the GPU from a geometry program's first draw to the query's
    // end (plain draws before it counted by the frontend, after it by the GPU too).
    GLuint plain = program_of(vs_text, NULL, "#version 330 core\nout vec4 o;\nvoid main() { o = vec4(1.0); }\n", NULL, 0);
    EXPECT(plain != 0);
    GLuint queries[3] = {0, 0, 0};
    glGenQueries(3, queries);
    GLuint value = 0;
    glBeginQuery(GL_PRIMITIVES_GENERATED_, queries[0]);
    glUseProgram(program);
    glDrawArrays(GL_POINTS, 0, 3);
    NO_ERROR();
    glEndQuery(GL_PRIMITIVES_GENERATED_);
    glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &value);
    EXPECT(value == 6);
    glBeginQuery(GL_PRIMITIVES_GENERATED_, queries[0]);
    glUseProgram(plain);
    glDrawArrays(GL_POINTS, 0, 3);
    glUseProgram(program);
    glDrawArrays(GL_POINTS, 0, 3);
    (void)pixel_at(0, 0);
    glUseProgram(plain);
    glDrawArrays(GL_POINTS, 0, 2);
    glEndQuery(GL_PRIMITIVES_GENERATED_);
    glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &value);
    EXPECT(value == 3 + 6 + 2);
    // A segment begun in a pass (after a plain draw there) going on in another framebuffer's pass.
    GLuint other = 0, color_buffer = 0;
    glGenFramebuffers(1, &other);
    glGenRenderbuffers(1, &color_buffer);
    glBindRenderbuffer(GL_RENDERBUFFER, color_buffer);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
    glBindFramebuffer(GL_FRAMEBUFFER, other);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_buffer);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBeginQuery(GL_PRIMITIVES_GENERATED_, queries[0]);
    glUseProgram(plain);
    glDrawArrays(GL_POINTS, 0, 3);
    glUseProgram(program);
    glDrawArrays(GL_POINTS, 0, 3);
    glBindFramebuffer(GL_FRAMEBUFFER, other);
    glDrawArrays(GL_POINTS, 0, 2);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDrawArrays(GL_POINTS, 0, 1);
    // A plain draw right after: the frontend's alone.
    glUseProgram(plain);
    glDrawArrays(GL_POINTS, 0, 1);
    glEndQuery(GL_PRIMITIVES_GENERATED_);
    NO_ERROR();
    glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &value);
    EXPECT(value == 3 + 6 + 4 + 2 + 1);
    // Geometry draws on both sides of a flush.
    glUseProgram(program);
    glBeginQuery(GL_PRIMITIVES_GENERATED_, queries[0]);
    glDrawArrays(GL_POINTS, 0, 3);
    (void)pixel_at(0, 0);
    glDrawArrays(GL_POINTS, 0, 1);
    glEndQuery(GL_PRIMITIVES_GENERATED_);
    glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &value);
    EXPECT(value == 6 + 2);
    glDeleteFramebuffers(1, &other);
    glDeleteRenderbuffers(1, &color_buffer);
    // A strip of four emitted vertices a point: two triangles.
    glUseProgram(strips);
    glBeginQuery(GL_PRIMITIVES_GENERATED_, queries[0]);
    glDrawArrays(GL_POINTS, 0, 2);
    glEndQuery(GL_PRIMITIVES_GENERATED_);
    glGetQueryObjectuiv(queries[0], GL_QUERY_RESULT, &value);
    EXPECT(value == 4);
    // Primitives written into a range of three records, generated six.
    glUseProgram(program);
    glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1], 0, 60);
    glBeginQuery(GL_PRIMITIVES_GENERATED_, queries[1]);
    glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, queries[2]);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 3);
    glEndTransformFeedback();
    glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
    glEndQuery(GL_PRIMITIVES_GENERATED_);
    NO_ERROR();
    glGetQueryObjectuiv(queries[2], GL_QUERY_RESULT, &value);
    EXPECT(value == 3);
    glGetQueryObjectuiv(queries[1], GL_QUERY_RESULT, &value);
    EXPECT(value == 6);
    glDeleteQueries(3, queries);
    NO_ERROR();
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
    glUseProgram(0);
}

static void core_phase(void) {
    GLuint vao = 0, buffer = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    // Two points, then a line with adjacency whose second vertex is at (0.5, 0.5).
    static const float corners[12] = {-0.5f, -0.5f, 0.5f, -0.5f, -0.9f, 0.9f, 0.5f, 0.5f, 0.9f, 0.9f, 0.95f, 0.95f};
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);
    glViewport(0, 0, W, H);
    glClearColor(0, 0, 0, 1);
    flat_adjacency_phase();
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);

    char log[1024] = {0};
    GLuint quads = program_of(vs_text, quads_gs, fs_text, log, sizeof log);
    if (!metal) {
        // Host Vulkan: no geometry stage.
        EXPECT(quads == 0 && strstr(log, "geometry stage") != NULL);
        return;
    }
    if (!quads) { fprintf(stderr, "link: %s\n", log); exit(1); }
    GLint value = 0;
    // The geometry stage's limits: GL 3.3's minimums.
    static const GLenum limits[6][2] = {{0x8DDF, 1024}, {0x9123, 64}, {0x9124, 128}, {0x8DE0, 256}, {0x8DE1, 1024}, {0x8C29, 16}};
    for (int k = 0; k < 6; k++) { value = 0; glGetIntegerv(limits[k][0], &value); EXPECT(value == (GLint)limits[k][1]); }
    NO_ERROR();
    glGetProgramiv(quads, GL_ATTACHED_SHADERS, &value);
    EXPECT(value == 3);
    glGetProgramiv(quads, GL_GEOMETRY_VERTICES_OUT_, &value);
    EXPECT(value == 4);
    glGetProgramiv(quads, GL_GEOMETRY_INPUT_TYPE_, &value);
    EXPECT(value == GL_POINTS);
    glGetProgramiv(quads, GL_GEOMETRY_OUTPUT_TYPE_, &value);
    EXPECT(value == GL_TRIANGLE_STRIP);
    glUseProgram(quads);
    glUniform1f(glGetUniformLocation(quads, "half_size"), 0.25f);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 2);
    NO_ERROR();
    // Quads of 4 pixels around (4, 4) and (12, 4).
    EXPECT(pixel_at(4, 4) == 0xff0000ffu && pixel_at(3, 3) == 0xff0000ffu && pixel_at(12, 4) == 0xff0000ffu);
    EXPECT(pixel_at(8, 4) == 0xff000000u && pixel_at(4, 12) == 0xff000000u && pixel_at(1, 1) == 0xff000000u);
    // Another mode than the program's input: refused.
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ERROR_IS(GL_INVALID_OPERATION);

    // Lines with adjacency: a green quad at the line's second vertex (0.5, 0.5), pixel (12, 12).
    GLuint adjacent = program_of(vs_text, adjacency_gs, fs_text, log, sizeof log);
    if (!adjacent) { fprintf(stderr, "link: %s\n", log); exit(1); }
    glUseProgram(adjacent);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_LINES_ADJACENCY_, 2, 4);
    NO_ERROR();
    EXPECT(pixel_at(12, 12) == 0xff00ff00u && pixel_at(4, 4) == 0xff000000u);
    glDrawArrays(GL_POINTS, 0, 1);
    ERROR_IS(GL_INVALID_OPERATION);

    // Triangles through a geometry program, back faces culled (a strip's odd triangle keeps its winding): a strip's quad in
    // the lower left (pixels 0-7), two instances of an indexed quad's (the second at x 8-15), and a fan's in the top half.
    GLuint triangles = program_of(triangles_vs, triangles_gs, fs_text, log, sizeof log);
    if (!triangles) { fprintf(stderr, "link: %s\n", log); exit(1); }
    static const float quad[16] = {-1, -1, 0, -1, -1, 0, 0, 0, -1, 0, 1, 0, 1, 1, -1, 1};
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glUseProgram(triangles);
    glEnable(GL_CULL_FACE);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    NO_ERROR();
    EXPECT(pixel_at(1, 1) == 0xff0000ffu && pixel_at(6, 6) == 0xff00ffffu && pixel_at(9, 1) == 0xff000000u);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint indices = 0;
    glGenBuffers(1, &indices);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    static const uint16_t quad_indices[6] = {0, 1, 2, 2, 1, 3};
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof quad_indices, quad_indices, GL_STATIC_DRAW);
    glUniform2f(glGetUniformLocation(triangles, "shift"), 1.0f, 0.0f);
    glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, 0, 2);
    NO_ERROR();
    EXPECT(pixel_at(1, 1) == 0xff0000ffu && pixel_at(6, 6) == 0xff00ffffu && pixel_at(9, 1) == 0xff0000ffu && pixel_at(14, 6) == 0xff00ffffu);
    EXPECT(pixel_at(4, 12) == 0xff000000u);
    glUniform2f(glGetUniformLocation(triangles, "shift"), 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_FAN, 4, 4);
    NO_ERROR();
    EXPECT(pixel_at(14, 9) == 0xff0000ffu && pixel_at(1, 14) == 0xff00ffffu && pixel_at(4, 4) == 0xff000000u);
    glDisable(GL_CULL_FACE);

    // Lines: a blue quad at each line's start; a loop's closing line starts at its last vertex, (12, 12), a strip's does not.
    GLuint lines = program_of(vs_text, lines_gs, fs_text, log, sizeof log);
    if (!lines) { fprintf(stderr, "link: %s\n", log); exit(1); }
    static const float path[6] = {-0.5f, -0.5f, 0.5f, -0.5f, 0.5f, 0.5f};
    glBufferData(GL_ARRAY_BUFFER, sizeof path, path, GL_STATIC_DRAW);
    glUseProgram(lines);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_LINE_LOOP, 0, 3);
    NO_ERROR();
    EXPECT(pixel_at(4, 4) == 0xffff0000u && pixel_at(12, 4) == 0xffff0000u && pixel_at(12, 12) == 0xffff0000u);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_LINE_STRIP, 0, 3);
    NO_ERROR();
    EXPECT(pixel_at(4, 4) == 0xffff0000u && pixel_at(12, 4) == 0xffff0000u && pixel_at(12, 12) == 0xff000000u);

    // A flat varying of emitted triangles: a full-surface strip of four vertices (red, green, blue, white) from one point,
    // its first triangle the lower left. GL's last vertex convention (the default): blue and white; the first: red and green.
    GLuint flat = program_of(vs_text, flat_gs, flat_fs, log, sizeof log);
    if (!flat) { fprintf(stderr, "link: %s\n", log); exit(1); }
    static const float origin[2] = {0, 0};
    glBufferData(GL_ARRAY_BUFFER, sizeof origin, origin, GL_STATIC_DRAW);
    glUseProgram(flat);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 1);
    NO_ERROR();
    EXPECT(pixel_at(1, 1) == 0xffff0000u && pixel_at(14, 14) == 0xffffffffu);
    ProvokingVertex provoking = (ProvokingVertex)eglGetProcAddress("glProvokingVertex");
    EXPECT(provoking != NULL);
    provoking(GL_FIRST_VERTEX_CONVENTION_);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 1);
    NO_ERROR();
    EXPECT(pixel_at(1, 1) == 0xff0000ffu && pixel_at(14, 14) == 0xff00ff00u);
    // Line mode: the emitted triangles' edges (the surface's top and right rows lit, the triangles' insides not).
    PolygonMode polygon_mode = (PolygonMode)eglGetProcAddress("glPolygonMode");
    EXPECT(polygon_mode != NULL);
    polygon_mode(GL_FRONT_AND_BACK, GL_LINE_);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 1);
    NO_ERROR();
    EXPECT(pixel_at(4, 9) == 0xff000000u && pixel_at(10, 4) == 0xff000000u && pixel_at(15, 4) != 0xff000000u && pixel_at(4, 15) != 0xff000000u);
    polygon_mode(GL_FRONT_AND_BACK, GL_FILL_);

    // Emitted points of gl_PointSize 4 at (4, 8) and (12, 8): 16 pixels each.
    GLuint points = program_of(vs_text, points_gs, fs_text, log, sizeof log);
    if (!points) { fprintf(stderr, "link: %s\n", log); exit(1); }
    glUseProgram(points);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 1);
    NO_ERROR();
    uint32_t image[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, image);
    int lit = 0;
    for (int i = 0; i < W * H; i++) lit += image[i] == 0xffff00ffu;
    EXPECT(lit == 32 && pixel_at(4, 8) == 0xffff00ffu && pixel_at(12, 8) == 0xffff00ffu);

    // A geometry stage sampling a texture: texel (1, 0) of a 2-by-1 texture over the surface.
    GLuint sampling = program_of(vs_text, sampling_gs, fs_text, log, sizeof log);
    if (!sampling) { fprintf(stderr, "link: %s\n", log); exit(1); }
    GLuint tint = 0;
    glGenTextures(1, &tint);
    glBindTexture(GL_TEXTURE_2D, tint);
    static const uint32_t texels[2] = {0xff0000ffu, 0xff204080u};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glUseProgram(sampling);
    glUniform1i(glGetUniformLocation(sampling, "tint"), 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 1);
    NO_ERROR();
    EXPECT(pixel_at(5, 5) == 0xff204080u);

    // Uniform blocks a geometry stage reads: one (set 2 direct on Metal), then two (their dynamic offsets), from buffers at
    // offsets within one buffer.
    GLuint blocks = 0;
    glGenBuffers(1, &blocks);
    glBindBuffer(GL_UNIFORM_BUFFER, blocks);
    float block_data[128] = {0};
    block_data[0] = 0.25f; block_data[3] = 1.0f;         // first at 0: (0.25, 0, 0, 1)
    block_data[65] = 0.5f;                               // second at 256: (0, 0.5, 0, 0)
    glBufferData(GL_UNIFORM_BUFFER, sizeof block_data, block_data, GL_STATIC_DRAW);
    glBindBufferRange(GL_UNIFORM_BUFFER, 0, blocks, 0, 16);
    glBindBufferRange(GL_UNIFORM_BUFFER, 1, blocks, 256, 16);
    GLuint one = program_of(vs_text, block_gs, fs_text, log, sizeof log);
    if (!one) { fprintf(stderr, "link: %s\n", log); exit(1); }
    glUniformBlockBinding(one, glGetUniformBlockIndex(one, "First"), 0);
    glUseProgram(one);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 1);
    NO_ERROR();
    EXPECT(pixel_at(5, 5) == 0xff000040u);
    GLuint two = program_of(vs_text, blocks_gs, fs_text, log, sizeof log);
    if (!two) { fprintf(stderr, "link: %s\n", log); exit(1); }
    glUniformBlockBinding(two, glGetUniformBlockIndex(two, "First"), 0);
    glUniformBlockBinding(two, glGetUniformBlockIndex(two, "Second"), 1);
    glUseProgram(two);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 1);
    NO_ERROR();
    EXPECT(pixel_at(5, 5) == 0xff008040u);

    capture_phase();

    NO_ERROR();
}

// Whether pixel (x, y)'s centre lies inside triangle `t` (NDC corners) by more than a hundredth of a pixel (1), outside
// it so (0), or on an edge (-1, unchecked).
static int covered(int x, int y, const float *t) {
    const float px = (x + 0.5f) / (W / 2.0f) - 1.0f, py = (y + 0.5f) / (H / 2.0f) - 1.0f;
    float e[3];
    for (int k = 0; k < 3; k++) {
        const float *a = t + 2 * k, *b = t + 2 * ((k + 1) % 3);
        e[k] = ((b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0])) * (W / 2.0f);
        float length = sqrtf((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]));
        e[k] /= length;
    }
    const float sign = (e[0] + e[1] + e[2]) < 0 ? -1.0f : 1.0f;
    int inside = 1;
    for (int k = 0; k < 3; k++) {
        if (fabsf(e[k]) < 0.01f) return -1;
        if (e[k] * sign < 0) inside = 0;
    }
    return inside;
}

// Every pixel white inside one of `count` triangles and black outside them all (edges aside).
static void expect_triangles(const float *triangles, int count, int line) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int in = 0, unsure = 0;
            for (int t = 0; t < count; t++) {
                int c = covered(x, y, triangles + 6 * t);
                if (c < 0) unsure = 1; else in |= c;
            }
            if (unsure && !in) continue;
            uint32_t want = in ? 0xffffffffu : 0xff000000u;
            if (pixel_at(x, y) != want) { fprintf(stderr, "line %d: pixel (%d, %d) %08x, want %08x\n", line, x, y, pixel_at(x, y), want); exit(1); }
        }
}

// Adjacency without a geometry program: its primitives' own vertices drawn, the adjacent ones ignored. Triangles
// with adjacency (0, 2, 4); a strip with adjacency of 8 vertices (triangles (0, 2, 4) and (4, 2, 6)) drawn by indices,
// restarted, and a second of 6 (one triangle); lines with adjacency their (1, 2), a row. The adjacent vertices sit at the
// top right corner, which stays black.
static void flat_adjacency_phase(void) {
    GLuint plain = program_of(vs_text, NULL, "#version 330 core\nout vec4 o;\nvoid main() { o = vec4(1.0); }\n", NULL, 0);
    EXPECT(plain != 0);
    glUseProgram(plain);
    const float far = 0.98f;
    const float triangles[12] = {-1, -1, far, far, 0, -1, far, far, -1, 0, far, far};
    glBufferData(GL_ARRAY_BUFFER, sizeof triangles, triangles, GL_STATIC_DRAW);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES_ADJACENCY_, 0, 6);
    NO_ERROR();
    const float expected_one[6] = {-1, -1, 0, -1, -1, 0};
    expect_triangles(expected_one, 1, __LINE__);
    // The strip's vertices (even ones its own): 0 (-1, 0.1), 2 (0, 0.1), 4 (-1, 0.6), 6 (0, 0.6); the second strip's 8
    // (0.2, -1), 10 (0.9, -1), 12 (0.2, -0.3).
    const float strip[28] = {-1, 0.1f, far, far, 0, 0.1f, far, far, -1, 0.6f, far, far, 0, 0.6f, far, far,
                             0.2f, -1, far, far, 0.9f, -1, far, far, 0.2f, -0.3f, far, far};
    glBufferData(GL_ARRAY_BUFFER, sizeof strip, strip, GL_STATIC_DRAW);
    const GLuint indices[15] = {0, 1, 2, 3, 4, 5, 6, 7, 0xffffffffu, 8, 9, 10, 11, 12, 13};
    GLuint elements = 0;
    glGenBuffers(1, &elements);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, elements);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices, GL_STATIC_DRAW);
    // GL 3.3's own restart index.
    ((PrimitiveRestartIndex)eglGetProcAddress("glPrimitiveRestartIndex"))(0xffffffffu);
    glEnable(GL_PRIMITIVE_RESTART_);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawElements(GL_TRIANGLE_STRIP_ADJACENCY_, 15, GL_UNSIGNED_INT, 0);
    NO_ERROR();
    glDisable(GL_PRIMITIVE_RESTART_);
    const float expected_strip[18] = {-1, 0.1f, 0, 0.1f, -1, 0.6f,   -1, 0.6f, 0, 0.1f, 0, 0.6f,   0.2f, -1, 0.9f, -1, 0.2f, -0.3f};
    expect_triangles(expected_strip, 3, __LINE__);
    // Lines with adjacency: (a, b, c, d) draws (b, c), a row at y = -0.5 + half a pixel from x -0.5 to 0.5.
    const float lines[8] = {far, far, -0.5f, -0.5f + 1.0f / H, 0.5f, -0.5f + 1.0f / H, far, far};
    glBufferData(GL_ARRAY_BUFFER, sizeof lines, lines, GL_STATIC_DRAW);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_LINES_ADJACENCY_, 0, 4);
    NO_ERROR();
    EXPECT(pixel_at(6, 4) == 0xffffffffu && pixel_at(9, 4) == 0xffffffffu);
    EXPECT(pixel_at(15, 15) == 0xff000000u && pixel_at(6, 8) == 0xff000000u);
    glDeleteBuffers(1, &elements);
}

// Texel (x, y) of `texture`'s layer `layer` (a cube's face by `face_target`, else an array's or 3D texture's layer).
static uint32_t layer_pixel(GLuint texture, GLenum face_target, int layer, int x, int y) {
    GLint drawn = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &drawn);
    GLuint reader = 0;
    glGenFramebuffers(1, &reader);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, reader);
    if (face_target) glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, face_target, texture, 0);
    else glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, layer);
    EXPECT(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    uint32_t pixel = pixel_at(x, y);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)drawn);
    glDeleteFramebuffers(1, &reader);
    return pixel;
}

static const char *layer_gs =
    "#version 330 core\n"
    "layout(points) in;\n"
    "layout(triangle_strip, max_vertices = 4) out;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "        gl_Position = vec4((i & 1) == 0 ? -1.0 : 1.0, (i & 2) == 0 ? -1.0 : 1.0, 0.0, 1.0);\n"
    "        gl_Layer = gl_PrimitiveIDIn;\n"
    "        color = vec4(gl_PrimitiveIDIn == 0 ? 1.0 : 0.0, gl_PrimitiveIDIn == 1 ? 1.0 : 0.0, gl_PrimitiveIDIn == 2 ? 1.0 : 0.0, 1.0);\n"
    "        EmitVertex();\n"
    "    }\n"
    "}\n";

static void layered_phase(void) {
    FramebufferTexture framebuffer_texture = (FramebufferTexture)eglGetProcAddress("glFramebufferTexture");
    EXPECT(framebuffer_texture != NULL);
    GLuint array = 0, cube = 0, volume = 0, flat = 0;
    glGenTextures(1, &array);
    glBindTexture(GL_TEXTURE_2D_ARRAY, array);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA8, W, H, 3);
    glGenTextures(1, &cube);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
    glTexStorage2D(GL_TEXTURE_CUBE_MAP, 1, GL_RGBA8, W, H);
    glGenTextures(1, &volume);
    glBindTexture(GL_TEXTURE_3D, volume);
    glTexStorage3D(GL_TEXTURE_3D, 1, GL_RGBA8, W, H, 4);
    glGenTextures(1, &flat);
    glBindTexture(GL_TEXTURE_2D, flat);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H);
    NO_ERROR();

    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    framebuffer_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, array, 0);
    NO_ERROR();
    GLint value = 0;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_LAYERED_, &value);
    EXPECT(value == GL_TRUE);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    // A layered and a plain attachment: incomplete.
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, flat, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_LAYERED_, &value);
    EXPECT(value == GL_TRUE);
    glViewport(0, 0, W, H);
    glUseProgram(0);

    // Whole: every layer blue. Scissored to the left half: green there, every layer. Through a mask of red alone: red
    // added, every layer on Metal, layer 0 alone on host Vulkan.
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    NO_ERROR();
    EXPECT(pixel_at(3, 3) == 0xffff0000u);
    for (int k = 0; k < 3; k++) EXPECT(layer_pixel(array, 0, k, 12, 12) == 0xffff0000u);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, W / 2, H);
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    for (int k = 0; k < 3; k++) EXPECT(layer_pixel(array, 0, k, 3, 3) == 0xff00ff00u && layer_pixel(array, 0, k, 12, 3) == 0xffff0000u);
    glColorMask(GL_TRUE, GL_FALSE, GL_FALSE, GL_FALSE);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    NO_ERROR();
    for (int k = 0; k < 3; k++) {
        int reddened = metal || k == 0;
        EXPECT(layer_pixel(array, 0, k, 3, 3) == (reddened ? 0xff00ffffu : 0xff00ff00u));
        EXPECT(layer_pixel(array, 0, k, 12, 3) == (reddened ? 0xffff00ffu : 0xffff0000u));
    }

    // A cube's six faces, a 3D texture's four slices.
    framebuffer_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, cube, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearColor(1, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    for (int f = 0; f < 6; f++) EXPECT(layer_pixel(cube, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, 5, 5) == 0xff00ffffu);
    framebuffer_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, volume, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearColor(0, 1, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    for (int k = 0; k < 4; k++) EXPECT(layer_pixel(volume, 0, k, 5, 5) == 0xffffff00u);
    NO_ERROR();
    if (!metal) { glBindFramebuffer(GL_FRAMEBUFFER, 0); return; }

    // gl_Layer: three points, each primitive's quad in layer gl_PrimitiveIDIn, red, green and blue.
    framebuffer_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, array, 0);
    char log[1024] = {0};
    GLuint layering = program_of(vs_text, layer_gs, fs_text, log, sizeof log);
    if (!layering) { fprintf(stderr, "link: %s\n", log); exit(1); }
    static const float three[6] = {0, 0, 0, 0, 0, 0};
    glBufferData(GL_ARRAY_BUFFER, sizeof three, three, GL_STATIC_DRAW);
    glUseProgram(layering);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 3);
    NO_ERROR();
    EXPECT(layer_pixel(array, 0, 0, 7, 7) == 0xff0000ffu && layer_pixel(array, 0, 1, 7, 7) == 0xff00ff00u && layer_pixel(array, 0, 2, 7, 7) == 0xffff0000u);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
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

    // ES 3.0: no geometry shaders, no adjacency modes.
    const EGLint es3_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    EXPECT(glCreateShader(GL_GEOMETRY_SHADER_) == 0);
    ERROR_IS(GL_INVALID_ENUM);
    glDrawArrays(GL_LINES_ADJACENCY_, 0, 4);
    ERROR_IS(GL_INVALID_ENUM);

    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
    core_phase();
    layered_phase();

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_geometry: ok");
    return 0;
}
