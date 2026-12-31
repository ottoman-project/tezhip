// Tezhip's program interface queries in an ES 3.1 context: each interface's resources, names, properties and
// locations against what the shaders declare, worked out here from GL ES 3.1's section 7.3.1 and std140's and std430's rules;
// separable programs of one stage, whose varyings are the program's inputs or outputs; compute; and the errors.
#include <stdarg.h>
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
    X(PFNGLGETPROGRAMINTERFACEIVPROC, glGetProgramInterfaceiv) X(PFNGLGETPROGRAMRESOURCEINDEXPROC, glGetProgramResourceIndex) \
    X(PFNGLGETPROGRAMRESOURCENAMEPROC, glGetProgramResourceName) X(PFNGLGETPROGRAMRESOURCEIVPROC, glGetProgramResourceiv) \
    X(PFNGLGETPROGRAMRESOURCELOCATIONPROC, glGetProgramResourceLocation) X(PFNGLCREATESHADERPROGRAMVPROC, glCreateShaderProgramv)
#define DECLARE(type, name) static type p_##name;
COMMANDS(DECLARE)

static GLuint linked(GLuint program) {
    GLint status = 0;
    glLinkProgram(program);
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

static void attach(GLuint program, GLenum stage, const char *text) {
    GLuint shader = glCreateShader(stage);
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    GLint status = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (!status) {
        char log[4096];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        fprintf(stderr, "compile failed:\n%s\n", log);
        exit(1);
    }
    glAttachShader(program, shader);
    glDeleteShader(shader);
}

static GLuint pair(const char *vertex, const char *fragment) {
    GLuint program = glCreateProgram();
    attach(program, GL_VERTEX_SHADER, vertex);
    attach(program, GL_FRAGMENT_SHADER, fragment);
    return program;
}

static void interface_is(int line, GLuint program, GLenum interface, int resources, int longest) {
    GLint count = -1, length = -1;
    p_glGetProgramInterfaceiv(program, interface, GL_ACTIVE_RESOURCES, &count);
    p_glGetProgramInterfaceiv(program, interface, GL_MAX_NAME_LENGTH, &length);
    NO_ERROR();
    if (count != resources || length != longest) {
        fprintf(stderr, "line %d: interface 0x%x has %d resources, names to %d; expected %d, %d\n", line, interface, count, length, resources, longest);
        exit(1);
    }
}
#define HAS(program, interface, resources, longest) interface_is(__LINE__, program, interface, resources, longest)

static GLuint index_of(int line, GLuint program, GLenum interface, const char *name) {
    GLuint index = p_glGetProgramResourceIndex(program, interface, name);
    NO_ERROR();
    if (index == GL_INVALID_INDEX) { fprintf(stderr, "line %d: no resource %s\n", line, name); exit(1); }
    return index;
}
#define INDEX(program, interface, name) index_of(__LINE__, program, interface, name)

// The resource `name` (as GL lists it) has each property of the list (pairs of a property and its value, ended by 0).
static void resource_is(int line, GLuint program, GLenum interface, const char *name, ...) {
    GLuint index = index_of(line, program, interface, name);
    char text[128];
    GLsizei length = -1;
    p_glGetProgramResourceName(program, interface, index, sizeof text, &length, text);
    if (strcmp(text, name) || length != (GLsizei)strlen(name)) { fprintf(stderr, "line %d: %s is named %s\n", line, name, text); exit(1); }
    GLenum props[20] = {GL_NAME_LENGTH};
    GLint wanted[20] = {(GLint)strlen(name) + 1}, got[20];
    int count = 1;
    va_list list;
    va_start(list, name);
    for (GLenum p; (p = va_arg(list, GLenum)) != 0; count++) { props[count] = p; wanted[count] = va_arg(list, int); }
    va_end(list);
    length = -1;
    p_glGetProgramResourceiv(program, interface, index, count, props, 20, &length, got);
    NO_ERROR();
    EXPECT(length == count);
    for (int k = 0; k < count; k++) {
        if (got[k] != wanted[k]) { fprintf(stderr, "line %d: %s's property 0x%x is %d, expected %d\n", line, name, props[k], got[k], wanted[k]); exit(1); }
    }
}
#define IS(program, interface, ...) resource_is(__LINE__, program, interface, __VA_ARGS__, 0)
#define STAGES(v, f, c) GL_REFERENCED_BY_VERTEX_SHADER, v, GL_REFERENCED_BY_FRAGMENT_SHADER, f, GL_REFERENCED_BY_COMPUTE_SHADER, c
#define VARIABLE(type, size) GL_TYPE, type, GL_ARRAY_SIZE, size
#define PLACE(block, offset, stride, matrix, rows) GL_BLOCK_INDEX, block, GL_OFFSET, offset, GL_ARRAY_STRIDE, stride, GL_MATRIX_STRIDE, matrix, GL_IS_ROW_MAJOR, rows
#define NOWHERE PLACE(-1, -1, -1, -1, 0)

static int location(GLuint program, GLenum interface, const char *name) {
    int at = p_glGetProgramResourceLocation(program, interface, name);
    NO_ERROR();
    return at;
}

// The one property's values of a resource, at most eight.
static int values(GLuint program, GLenum interface, GLuint index, GLenum prop, GLint *out) {
    GLsizei length = -1;
    p_glGetProgramResourceiv(program, interface, index, 1, &prop, 8, &length, out);
    NO_ERROR();
    return length;
}

// The variables GL_ACTIVE_VARIABLES lists for block `index` are the named ones, in any order.
static void variables_are(GLuint program, GLenum interface, GLuint index, GLenum variables, int count, const char *const *names) {
    GLint list[8], number = -1;
    EXPECT(values(program, interface, index, GL_NUM_ACTIVE_VARIABLES, &number) == 1 && number == count);
    EXPECT(values(program, interface, index, GL_ACTIVE_VARIABLES, list) == count);
    for (int k = 0; k < count; k++) {
        GLint wanted = (GLint)INDEX(program, variables, names[k]);
        int found = 0;
        for (int j = 0; j < count; j++) found += list[j] == wanted;
        EXPECT(found == 1);
    }
}

static void check_draw_program(void) {
    GLuint program = pair(
        "#version 310 es\n"
        "in vec4 position; in mat3x2 turn; layout(location = 7) in ivec2 whole; in float idle;\n"
        "struct S { float a; vec3 b[2]; };\n"
        "uniform S one[2]; uniform mat2 m; uniform sampler2D seen; layout(location = 9) uniform float array[3]; uniform float unread;\n"
        "layout(std140) uniform Shared { vec3 a; float b[2]; layout(row_major) mat3x2 c; };\n"
        "flat out ivec2 v_whole; out vec2 v;\n"
        "void main() { v_whole = whole + ivec2(gl_VertexID); v = one[1].b[1].xy + one[0].a + m * turn[0] + textureLod(seen, turn[1] + turn[2], 0.0).xy;\n"
        "    gl_Position = position * array[2] * a.x * b[1] * c[0].x; }\n",
        "#version 310 es\n"
        "precision highp float;\n"
        "layout(std140) uniform Shared { vec3 a; float b[2]; layout(row_major) mat3x2 c; };\n"
        "layout(std140, binding = 5) uniform Many { vec4 x; uint n; } many[2];\n"
        "layout(binding = 3, offset = 8) uniform atomic_uint hits[2]; layout(binding = 3, offset = 4) uniform atomic_uint lone;\n"
        "layout(location = 9) uniform float array[3];\n"
        "flat in ivec2 v_whole; in vec2 v;\n"
        "layout(location = 1) out vec4 colors[2]; layout(location = 0) out uvec2 first;\n"
        "void main() { colors[0] = vec4(v, a.xy) * array[0]; colors[1] = many[0].x + many[1].x; first = uvec2(v_whole) + atomicCounterIncrement(hits[1]) + atomicCounter(lone);\n"
        "    gl_FragDepth = 0.5; }\n");
    glBindAttribLocation(program, 2, "turn");
    glBindAttribLocation(program, 0, "position");
    // Not linked: no resources, and no locations to ask for.
    HAS(program, GL_UNIFORM, 0, 0);
    EXPECT(p_glGetProgramResourceIndex(program, GL_UNIFORM, "m") == GL_INVALID_INDEX);
    p_glGetProgramResourceLocation(program, GL_UNIFORM, "m");
    ERROR_IS(GL_INVALID_OPERATION);
    linked(program);

    // Inputs: the vertex stage's, gl_VertexID included and the unread `idle` not.
    HAS(program, GL_PROGRAM_INPUT, 4, 12);
    IS(program, GL_PROGRAM_INPUT, "position", VARIABLE(GL_FLOAT_VEC4, 1), GL_LOCATION, 0, STAGES(1, 0, 0));
    IS(program, GL_PROGRAM_INPUT, "turn", VARIABLE(GL_FLOAT_MAT3x2, 1), GL_LOCATION, 2, STAGES(1, 0, 0));
    IS(program, GL_PROGRAM_INPUT, "whole", VARIABLE(GL_INT_VEC2, 1), GL_LOCATION, 7, STAGES(1, 0, 0));
    IS(program, GL_PROGRAM_INPUT, "gl_VertexID", VARIABLE(GL_INT, 1), GL_LOCATION, -1, STAGES(1, 0, 0));
    EXPECT(location(program, GL_PROGRAM_INPUT, "turn") == 2 && location(program, GL_PROGRAM_INPUT, "gl_VertexID") == -1);
    EXPECT(location(program, GL_PROGRAM_INPUT, "idle") == -1 && location(program, GL_PROGRAM_INPUT, "first") == -1);

    // Outputs: the fragment stage's.
    HAS(program, GL_PROGRAM_OUTPUT, 3, 13);
    IS(program, GL_PROGRAM_OUTPUT, "colors[0]", VARIABLE(GL_FLOAT_VEC4, 2), GL_LOCATION, 1, STAGES(0, 1, 0));
    IS(program, GL_PROGRAM_OUTPUT, "first", VARIABLE(GL_UNSIGNED_INT_VEC2, 1), GL_LOCATION, 0, STAGES(0, 1, 0));
    IS(program, GL_PROGRAM_OUTPUT, "gl_FragDepth", VARIABLE(GL_FLOAT, 1), GL_LOCATION, -1, STAGES(0, 1, 0));
    EXPECT(location(program, GL_PROGRAM_OUTPUT, "colors") == 1 && location(program, GL_PROGRAM_OUTPUT, "colors[1]") == 2);
    EXPECT(location(program, GL_PROGRAM_OUTPUT, "colors[2]") == -1 && INDEX(program, GL_PROGRAM_OUTPUT, "colors") == INDEX(program, GL_PROGRAM_OUTPUT, "colors[0]"));
    EXPECT(p_glGetProgramResourceIndex(program, GL_PROGRAM_OUTPUT, "colors[1]") == GL_INVALID_INDEX);

    // Uniforms, as glGetUniformLocation and the block's std140 layout have them.
    GLint active = 0;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &active);
    HAS(program, GL_UNIFORM, active, (int)sizeof "one[1].b[0]");
    EXPECT(p_glGetProgramResourceIndex(program, GL_UNIFORM, "unread") == GL_INVALID_INDEX);
    IS(program, GL_UNIFORM, "one[1].b[0]", VARIABLE(GL_FLOAT_VEC3, 2), NOWHERE, GL_ATOMIC_COUNTER_BUFFER_INDEX, -1, GL_LOCATION, glGetUniformLocation(program, "one[1].b"), STAGES(1, 0, 0));
    IS(program, GL_UNIFORM, "m", VARIABLE(GL_FLOAT_MAT2, 1), NOWHERE, STAGES(1, 0, 0));
    IS(program, GL_UNIFORM, "seen", VARIABLE(GL_SAMPLER_2D, 1), NOWHERE, GL_LOCATION, glGetUniformLocation(program, "seen"));
    IS(program, GL_UNIFORM, "array[0]", VARIABLE(GL_FLOAT, 3), NOWHERE, GL_LOCATION, 9, STAGES(1, 1, 0));
    EXPECT(location(program, GL_UNIFORM, "array[2]") == 11 && location(program, GL_UNIFORM, "array[3]") == -1 && location(program, GL_UNIFORM, "array[02]") == -1);
    EXPECT(location(program, GL_UNIFORM, "a") == -1 && location(program, GL_UNIFORM, "lone") == -1);
    int shared = (int)INDEX(program, GL_UNIFORM_BLOCK, "Shared");
    IS(program, GL_UNIFORM, "a", VARIABLE(GL_FLOAT_VEC3, 1), PLACE(shared, 0, 0, 0, 0), GL_LOCATION, -1, STAGES(1, 1, 0));
    IS(program, GL_UNIFORM, "b[0]", VARIABLE(GL_FLOAT, 2), PLACE(shared, 16, 16, 0, 0), STAGES(1, 1, 0));
    IS(program, GL_UNIFORM, "c", VARIABLE(GL_FLOAT_MAT3x2, 1), PLACE(shared, 48, 0, 16, 1), STAGES(1, 1, 0));
    IS(program, GL_UNIFORM, "Many.n", VARIABLE(GL_UNSIGNED_INT, 1), PLACE((int)INDEX(program, GL_UNIFORM_BLOCK, "Many"), 16, 0, 0, 0), STAGES(0, 1, 0));
    IS(program, GL_UNIFORM, "hits[0]", VARIABLE(GL_UNSIGNED_INT_ATOMIC_COUNTER, 2), PLACE(-1, 8, 4, 0, 0), GL_ATOMIC_COUNTER_BUFFER_INDEX, 0, GL_LOCATION, -1, STAGES(0, 1, 0));
    IS(program, GL_UNIFORM, "lone", VARIABLE(GL_UNSIGNED_INT_ATOMIC_COUNTER, 1), PLACE(-1, 4, 0, 0, 0), GL_ATOMIC_COUNTER_BUFFER_INDEX, 0);
    GLuint counter = INDEX(program, GL_UNIFORM, "hits");
    GLint offset = -1;
    glGetActiveUniformsiv(program, 1, &counter, GL_UNIFORM_OFFSET, &offset);
    EXPECT(offset == 8);

    // Uniform blocks, by the array's name too; a binding follows glUniformBlockBinding.
    HAS(program, GL_UNIFORM_BLOCK, 3, 8);
    glUniformBlockBinding(program, (GLuint)shared, 11);
    IS(program, GL_UNIFORM_BLOCK, "Shared", GL_BUFFER_BINDING, 11, GL_BUFFER_DATA_SIZE, 80, GL_NUM_ACTIVE_VARIABLES, 3, STAGES(1, 1, 0));
    IS(program, GL_UNIFORM_BLOCK, "Many[1]", GL_BUFFER_BINDING, 6, GL_BUFFER_DATA_SIZE, 32, GL_NUM_ACTIVE_VARIABLES, 2, STAGES(0, 1, 0));
    EXPECT(INDEX(program, GL_UNIFORM_BLOCK, "Many") == INDEX(program, GL_UNIFORM_BLOCK, "Many[0]"));
    variables_are(program, GL_UNIFORM_BLOCK, (GLuint)shared, GL_UNIFORM, 3, (const char *[]){"a", "b", "c"});
    variables_are(program, GL_UNIFORM_BLOCK, INDEX(program, GL_UNIFORM_BLOCK, "Many[1]"), GL_UNIFORM, 2, (const char *[]){"Many.x", "Many.n"});

    // The counters' buffer, which has no name.
    GLint got[8], most = -1;
    p_glGetProgramInterfaceiv(program, GL_ATOMIC_COUNTER_BUFFER, GL_ACTIVE_RESOURCES, &most);
    EXPECT(most == 1);
    p_glGetProgramInterfaceiv(program, GL_ATOMIC_COUNTER_BUFFER, GL_MAX_NUM_ACTIVE_VARIABLES, &most);
    EXPECT(most == 2);
    p_glGetProgramInterfaceiv(program, GL_UNIFORM_BLOCK, GL_MAX_NUM_ACTIVE_VARIABLES, &most);
    EXPECT(most == 3);
    variables_are(program, GL_ATOMIC_COUNTER_BUFFER, 0, GL_UNIFORM, 2, (const char *[]){"hits", "lone"});
    EXPECT(values(program, GL_ATOMIC_COUNTER_BUFFER, 0, GL_BUFFER_BINDING, got) == 1 && got[0] == 3);
    EXPECT(values(program, GL_ATOMIC_COUNTER_BUFFER, 0, GL_BUFFER_DATA_SIZE, got) == 1 && got[0] == 16);
    EXPECT(values(program, GL_ATOMIC_COUNTER_BUFFER, 0, GL_REFERENCED_BY_FRAGMENT_SHADER, got) == 1 && got[0] == 1);

    // As many values as fit: a list is cut short, and what is past the count stays.
    GLenum props[3] = {GL_BUFFER_DATA_SIZE, GL_ACTIVE_VARIABLES, GL_NUM_ACTIVE_VARIABLES};
    GLsizei length = -1;
    for (int k = 0; k < 8; k++) got[k] = -7;
    p_glGetProgramResourceiv(program, GL_UNIFORM_BLOCK, (GLuint)shared, 3, props, 3, &length, got);
    EXPECT(length == 3 && got[0] == 80 && got[1] >= 0 && got[2] >= 0 && got[3] == -7);
    p_glGetProgramResourceiv(program, GL_UNIFORM_BLOCK, (GLuint)shared, 3, props, 8, &length, got);
    EXPECT(length == 5 && got[4] == 3 && got[5] == -7);
    p_glGetProgramResourceiv(program, GL_UNIFORM_BLOCK, (GLuint)shared, 3, props, 0, NULL, NULL);
    char text[4] = "abc";
    p_glGetProgramResourceName(program, GL_UNIFORM_BLOCK, (GLuint)shared, 0, NULL, text);
    EXPECT(!strcmp(text, "abc"));
    p_glGetProgramResourceName(program, GL_UNIFORM_BLOCK, (GLuint)shared, 3, &length, text);
    EXPECT(!strcmp(text, "Sh") && length == 2 && text[3] == 0);
    NO_ERROR();

    GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    GLenum bad = GL_TEXTURE_2D, name_length = GL_NAME_LENGTH, block_index = GL_BLOCK_INDEX;
    p_glGetProgramInterfaceiv(12345, GL_UNIFORM, GL_ACTIVE_RESOURCES, got); ERROR_IS(GL_INVALID_VALUE);
    p_glGetProgramInterfaceiv(shader, GL_UNIFORM, GL_ACTIVE_RESOURCES, got); ERROR_IS(GL_INVALID_OPERATION);
    p_glGetProgramInterfaceiv(program, GL_TEXTURE_2D, GL_ACTIVE_RESOURCES, got); ERROR_IS(GL_INVALID_ENUM);
    p_glGetProgramInterfaceiv(program, GL_UNIFORM, GL_NAME_LENGTH, got); ERROR_IS(GL_INVALID_ENUM);
    p_glGetProgramInterfaceiv(program, GL_UNIFORM, GL_MAX_NUM_ACTIVE_VARIABLES, got); ERROR_IS(GL_INVALID_OPERATION);
    p_glGetProgramInterfaceiv(program, GL_ATOMIC_COUNTER_BUFFER, GL_MAX_NAME_LENGTH, got); ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(p_glGetProgramResourceIndex(program, GL_ATOMIC_COUNTER_BUFFER, "lone") == GL_INVALID_INDEX); ERROR_IS(GL_INVALID_ENUM);
    p_glGetProgramResourceName(program, GL_ATOMIC_COUNTER_BUFFER, 0, 4, NULL, text); ERROR_IS(GL_INVALID_ENUM);
    p_glGetProgramResourceName(program, GL_UNIFORM, (GLuint)active, 4, NULL, text); ERROR_IS(GL_INVALID_VALUE);
    p_glGetProgramResourceName(program, GL_UNIFORM, 0, -1, NULL, text); ERROR_IS(GL_INVALID_VALUE);
    EXPECT(p_glGetProgramResourceLocation(program, GL_BUFFER_VARIABLE, "m") == -1); ERROR_IS(GL_INVALID_ENUM);
    got[0] = -7;
    p_glGetProgramResourceiv(program, GL_UNIFORM, 0, 0, &name_length, 8, NULL, got); ERROR_IS(GL_INVALID_VALUE);
    p_glGetProgramResourceiv(program, GL_UNIFORM, 0, 1, &name_length, -1, NULL, got); ERROR_IS(GL_INVALID_VALUE);
    p_glGetProgramResourceiv(program, GL_UNIFORM, (GLuint)active, 1, &name_length, 8, NULL, got); ERROR_IS(GL_INVALID_VALUE);
    p_glGetProgramResourceiv(program, GL_UNIFORM, 0, 1, &bad, 8, NULL, got); ERROR_IS(GL_INVALID_ENUM);
    p_glGetProgramResourceiv(program, GL_PROGRAM_INPUT, 0, 1, &block_index, 8, NULL, got); ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(got[0] == -7);
    glDeleteShader(shader);
    glDeleteProgram(program);
}

// An array of arrays' uniforms: one resource per inner array, found and placed by its name with and without the last "[0]".
static void check_nested(void) {
    GLuint program = linked(pair("#version 310 es\nuniform mediump vec4 a[3][4][5]; void main() { gl_Position = vec4(0); for (int i = 0; i < 5; i++) gl_Position += a[2][1][i]; }\n",
        "#version 310 es\nprecision mediump float; out vec4 c; void main() { c = vec4(1); }\n"));
    GLint first = glGetUniformLocation(program, "a[2][1][0]");
    EXPECT(first >= 0 && glGetUniformLocation(program, "a[2][1]") == first && glGetUniformLocation(program, "a[2][1][3]") == first + 3);
    EXPECT(location(program, GL_UNIFORM, "a[2][1]") == first && location(program, GL_UNIFORM, "a[2][1][5]") == -1 && location(program, GL_UNIFORM, "a[2]") == -1);
    IS(program, GL_UNIFORM, "a[2][1][0]", VARIABLE(GL_FLOAT_VEC4, 5), NOWHERE, GL_LOCATION, first, STAGES(1, 0, 0));
    glDeleteProgram(program);
}

static void check_captures(void) {
    GLuint program = pair("#version 310 es\nin vec4 p; out vec2 a[3]; flat out uint b; void main() { a[0] = p.xy; a[1] = p.zw; a[2] = p.xx; b = 1u; gl_Position = p; }\n",
        "#version 310 es\nprecision highp float; in vec2 a[3]; flat in uint b; out vec4 c; void main() { c = vec4(a[0] + a[1], a[2] * float(b)); }\n");
    glTransformFeedbackVaryings(program, 4, (const char *[]){"b", "a[1]", "gl_Position", "a"}, GL_INTERLEAVED_ATTRIBS);
    GLint status = 0;
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    // (An element and its array overlap: when that does not link, the array alone is captured.)
    if (!status) glTransformFeedbackVaryings(program, 3, (const char *[]){"b", "gl_Position", "a"}, GL_INTERLEAVED_ATTRIBS);
    linked(program);
    HAS(program, GL_TRANSFORM_FEEDBACK_VARYING, status ? 4 : 3, 12);
    IS(program, GL_TRANSFORM_FEEDBACK_VARYING, "b", VARIABLE(GL_UNSIGNED_INT, 1));
    IS(program, GL_TRANSFORM_FEEDBACK_VARYING, "a", VARIABLE(GL_FLOAT_VEC2, 3));
    IS(program, GL_TRANSFORM_FEEDBACK_VARYING, "gl_Position", VARIABLE(GL_FLOAT_VEC4, 1));
    // A failed link leaves nothing to list.
    glTransformFeedbackVaryings(program, 1, (const char *[]){"none"}, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    HAS(program, GL_TRANSFORM_FEEDBACK_VARYING, 0, 0);
    HAS(program, GL_PROGRAM_INPUT, 0, 0);
    p_glGetProgramResourceLocation(program, GL_PROGRAM_INPUT, "p");
    ERROR_IS(GL_INVALID_OPERATION);
    glDeleteProgram(program);
}

static void check_separable(void) {
    const char *vertex = "#version 310 es\n"
        "struct T { vec2 a; mat2 b; };\n"
        "layout(location = 3) in vec4 p; uniform vec4 u;\n"
        "out vec4 plain; layout(location = 4) out vec3 placed[2]; layout(location = 8) out T t;\n"
        "void main() { plain = u; placed[0] = p.xyz; placed[1] = p.yzw; t.a = p.xy; t.b = mat2(1.0); gl_Position = p; gl_PointSize = 1.0; }\n";
    const char *fragment = "#version 310 es\n"
        "precision highp float;\n"
        "in vec4 plain; layout(location = 4) in vec3 placed[2]; layout(location = 1) uniform vec4 x; out vec4 color;\n"
        "void main() { color = plain + x + vec4(placed[1], gl_FragCoord.x); }\n";
    GLuint v = p_glCreateShaderProgramv(GL_VERTEX_SHADER, 1, &vertex), f = p_glCreateShaderProgramv(GL_FRAGMENT_SHADER, 1, &fragment);
    HAS(v, GL_PROGRAM_INPUT, 1, 2);
    IS(v, GL_PROGRAM_INPUT, "p", VARIABLE(GL_FLOAT_VEC4, 1), GL_LOCATION, 3, STAGES(1, 0, 0));
    HAS(v, GL_PROGRAM_OUTPUT, 6, 13);
    IS(v, GL_PROGRAM_OUTPUT, "plain", VARIABLE(GL_FLOAT_VEC4, 1), GL_LOCATION, -1, STAGES(1, 0, 0));
    IS(v, GL_PROGRAM_OUTPUT, "placed[0]", VARIABLE(GL_FLOAT_VEC3, 2), GL_LOCATION, 4, STAGES(1, 0, 0));
    IS(v, GL_PROGRAM_OUTPUT, "t.a", VARIABLE(GL_FLOAT_VEC2, 1), GL_LOCATION, 8);
    IS(v, GL_PROGRAM_OUTPUT, "t.b", VARIABLE(GL_FLOAT_MAT2, 1), GL_LOCATION, 9);
    IS(v, GL_PROGRAM_OUTPUT, "gl_Position", VARIABLE(GL_FLOAT_VEC4, 1), GL_LOCATION, -1, STAGES(1, 0, 0));
    IS(v, GL_PROGRAM_OUTPUT, "gl_PointSize", VARIABLE(GL_FLOAT, 1), GL_LOCATION, -1);
    EXPECT(location(v, GL_PROGRAM_OUTPUT, "placed[1]") == 5 && location(v, GL_PROGRAM_OUTPUT, "plain") == -1);
    HAS(v, GL_UNIFORM, 1, 2);
    HAS(f, GL_PROGRAM_INPUT, 3, 13);
    IS(f, GL_PROGRAM_INPUT, "plain", VARIABLE(GL_FLOAT_VEC4, 1), GL_LOCATION, -1, STAGES(0, 1, 0));
    IS(f, GL_PROGRAM_INPUT, "placed[0]", VARIABLE(GL_FLOAT_VEC3, 2), GL_LOCATION, 4, STAGES(0, 1, 0));
    IS(f, GL_PROGRAM_INPUT, "gl_FragCoord", VARIABLE(GL_FLOAT_VEC4, 1), GL_LOCATION, -1);
    HAS(f, GL_PROGRAM_OUTPUT, 1, 6);
    IS(f, GL_PROGRAM_OUTPUT, "color", VARIABLE(GL_FLOAT_VEC4, 1), GL_LOCATION, 0, STAGES(0, 1, 0));
    IS(f, GL_UNIFORM, "x", VARIABLE(GL_FLOAT_VEC4, 1), NOWHERE, GL_LOCATION, 1, STAGES(0, 1, 0));
    glDeleteProgram(v);
    glDeleteProgram(f);
}

static void check_compute(void) {
    GLuint program = glCreateProgram();
    attach(program, GL_COMPUTE_SHADER,
        "#version 310 es\n"
        "layout(local_size_x = 2) in;\n"
        "struct U { vec3 a; float b[2]; };\n"
        "layout(std430, binding = 2) buffer Data { uint n; mat3 m; U rows[4][3]; vec2 rest[]; } data;\n"
        "layout(std430) buffer Two { vec4 x; } two[2];\n"
        "layout(r32ui, binding = 1) uniform readonly highp uimage2D picture;\n"
        "void main() { data.rest[gl_GlobalInvocationID.x] = vec2(data.rows[1][2].a.xy) + data.m[0].xy; two[1].x = vec4(two[0].x.x, float(data.n), data.rows[0][0].b[1], float(imageLoad(picture, ivec2(0)).x)); }\n");
    linked(program);
    HAS(program, GL_PROGRAM_INPUT, 1, 22);
    IS(program, GL_PROGRAM_INPUT, "gl_GlobalInvocationID", VARIABLE(GL_UNSIGNED_INT_VEC3, 1), GL_LOCATION, -1, STAGES(0, 0, 1));
    HAS(program, GL_PROGRAM_OUTPUT, 0, 0);
    HAS(program, GL_UNIFORM, 1, 8);
    IS(program, GL_UNIFORM, "picture", VARIABLE(GL_UNSIGNED_INT_IMAGE_2D, 1), NOWHERE, STAGES(0, 0, 1));
    HAS(program, GL_SHADER_STORAGE_BLOCK, 3, 7);
    // std430: n 0, m 16 (columns of 16), rows 64 (a row is three U of 32 bytes: a at 0, b at 12, 20 bytes aligned to 16), rest 448.
    // The block's size counts one element of the runtime-sized array, and is aligned to 16.
    IS(program, GL_SHADER_STORAGE_BLOCK, "Data", GL_BUFFER_BINDING, 2, GL_BUFFER_DATA_SIZE, 464, STAGES(0, 0, 1));
    // (Without a declared binding each element of an array of blocks starts at 0.)
    IS(program, GL_SHADER_STORAGE_BLOCK, "Two[1]", GL_BUFFER_BINDING, 0, GL_BUFFER_DATA_SIZE, 16, GL_NUM_ACTIVE_VARIABLES, 1, STAGES(0, 0, 1));
    variables_are(program, GL_SHADER_STORAGE_BLOCK, INDEX(program, GL_SHADER_STORAGE_BLOCK, "Two"), GL_BUFFER_VARIABLE, 1, (const char *[]){"Two.x"});
    int data = (int)INDEX(program, GL_SHADER_STORAGE_BLOCK, "Data");
    IS(program, GL_BUFFER_VARIABLE, "Data.n", VARIABLE(GL_UNSIGNED_INT, 1), PLACE(data, 0, 0, 0, 0), GL_TOP_LEVEL_ARRAY_SIZE, 1, GL_TOP_LEVEL_ARRAY_STRIDE, 0);
    IS(program, GL_BUFFER_VARIABLE, "Data.m", VARIABLE(GL_FLOAT_MAT3, 1), PLACE(data, 16, 0, 16, 0));
    // The top-level array's first element stands for them all; the arrays within it are listed element by element.
    IS(program, GL_BUFFER_VARIABLE, "Data.rows[0][2].b[0]", VARIABLE(GL_FLOAT, 2), PLACE(data, 64 + 2 * 32 + 12, 4, 0, 0), GL_TOP_LEVEL_ARRAY_SIZE, 4,
        GL_TOP_LEVEL_ARRAY_STRIDE, 96, STAGES(0, 0, 1));
    EXPECT(p_glGetProgramResourceIndex(program, GL_BUFFER_VARIABLE, "Data.rows[1][2].b") == GL_INVALID_INDEX);
    IS(program, GL_BUFFER_VARIABLE, "Data.rest[0]", VARIABLE(GL_FLOAT_VEC2, 0), PLACE(data, 448, 8, 0, 0), GL_TOP_LEVEL_ARRAY_SIZE, 1, GL_TOP_LEVEL_ARRAY_STRIDE, 0);
    glDeleteProgram(program);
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
    check_draw_program();
    check_nested();
    check_captures();
    check_separable();
    check_compute();
    // An ES 3.0 context has none of them.
    EGLContext older = eglCreateContext(display, config, EGL_NO_CONTEXT, (EGLint[]){EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE});
    EXPECT(older && eglMakeCurrent(display, surface, surface, older));
    GLint got = -7;
    GLuint program = glCreateProgram();
    p_glGetProgramInterfaceiv(program, GL_UNIFORM, GL_ACTIVE_RESOURCES, &got);
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(got == -7);
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(display);
    puts("ok");
    return 0;
}
