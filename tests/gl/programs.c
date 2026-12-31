// Tezhip's GL ES 2.0 shaders and programs: sources, compiles and their logs
// through Rumi; attachment, attribute bindings, links and their logs; reflection (active attributes and
// uniforms, struct members and array elements by GL's names); uniform locations; every glUniform form and
// its type checks, read back with glGetUniform; deletion while attached or current; a failed relink
// keeping the last executable; one name space; programs shared between contexts.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e_ = glGetError(); if (e_ != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e_); exit(1); } } while (0)

static const char *vertex_text =
    "attribute vec4 position;\n"
    "attribute vec2 coord;\n"
    "uniform mat3 m;\n"
    "uniform float weights[4];\n"
    "varying vec2 v_coord;\n"
    "void main() {\n"
    "    v_coord = coord;\n"
    "    gl_Position = vec4(m * position.xyz, position.w) * (weights[0] + weights[1] + weights[2] + weights[3]);\n"
    "}\n";
static const char *fragment_text =
    "precision mediump float;\n"
    "struct S { vec3 a; float b; };\n"
    "uniform vec4 tint;\n"
    "uniform bool flag;\n"
    "uniform ivec2 n;\n"
    "uniform sampler2D tex;\n"
    "uniform S s[2];\n"
    "varying vec2 v_coord;\n"
    "void main() {\n"
    "    vec4 c = texture2D(tex, v_coord) * tint;\n"
    "    if (flag) c += vec4(s[1].a, s[0].b);\n"
    "    gl_FragColor = c + vec4(float(n.x + n.y));\n"
    "}\n";

static GLuint compiled(GLenum type, const char *text) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    GLint status = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (!status) {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        fprintf(stderr, "compile failed:\n%s\n", log);
        exit(1);
    }
    return shader;
}

int main(void) {
    EGLDisplay display = eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, NULL, EGL_NO_CONTEXT, es2);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
    GLint value = 0;
    GLboolean flag = GL_FALSE;
    glGetBooleanv(GL_SHADER_COMPILER, &flag);
    EXPECT(flag == GL_TRUE);
    glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &value);
    EXPECT(value >= 8);
    glGetIntegerv(GL_NUM_SHADER_BINARY_FORMATS, &value);
    EXPECT(value == 0);
    GLint range[2] = {0, 0}, precision = -1;
    glGetShaderPrecisionFormat(GL_FRAGMENT_SHADER, GL_MEDIUM_FLOAT, range, &precision);
    EXPECT(range[0] == 127 && range[1] == 127 && precision == 23);
    glGetShaderPrecisionFormat(GL_VERTEX_SHADER, GL_LOW_INT, range, &precision);
    EXPECT(range[0] == 31 && range[1] == 30 && precision == 0);

    // Sources: joined from several strings, with and without lengths.
    GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    EXPECT(shader != 0 && glIsShader(shader) && !glIsProgram(shader));
    const char *parts[3] = {"void main() ", "{ gl_Position = vec4(0.0); }XYZ", "\n"};
    const GLint lengths[3] = {-1, 28, -1};
    glShaderSource(shader, 3, parts, lengths);
    glGetShaderiv(shader, GL_SHADER_SOURCE_LENGTH, &value);
    const char *joined = "void main() { gl_Position = vec4(0.0); }\n";
    EXPECT(value == (GLint)strlen(joined) + 1);
    char text[256];
    GLsizei length = 0;
    glGetShaderSource(shader, sizeof text, &length, text);
    EXPECT(length == (GLsizei)strlen(joined) && strcmp(text, joined) == 0);
    glGetShaderSource(shader, 5, &length, text);
    EXPECT(length == 4 && strcmp(text, "void") == 0);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &value);
    EXPECT(value == GL_TRUE);
    glGetShaderiv(shader, GL_SHADER_TYPE, &value);
    EXPECT(value == GL_VERTEX_SHADER);

    // A compile error: the status false and glslang's form of log.
    GLuint broken = glCreateShader(GL_FRAGMENT_SHADER);
    const char *bad = "void main() { gl_FragColor = vec4(undeclared); }\n";
    glShaderSource(broken, 1, &bad, NULL);
    glCompileShader(broken);
    glGetShaderiv(broken, GL_COMPILE_STATUS, &value);
    EXPECT(value == GL_FALSE);
    glGetShaderiv(broken, GL_INFO_LOG_LENGTH, &value);
    EXPECT(value > 1);
    char log[1024];
    glGetShaderInfoLog(broken, sizeof log, &length, log);
    EXPECT(length == value - 1 && strstr(log, "ERROR: 0:1:") != NULL && strstr(log, "undeclared") != NULL);

    // One name space: errors by kind.
    GLuint program = glCreateProgram();
    EXPECT(program != 0 && program != shader && glIsProgram(program) && !glIsShader(program));
    glCompileShader(program);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glCompileShader(9999);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glLinkProgram(shader);
    EXPECT(glGetError() == GL_INVALID_OPERATION);

    // A link without a fragment shader fails with a log; attaching one twice is an error.
    glAttachShader(program, shader);
    glAttachShader(program, shader);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &value);
    EXPECT(value == GL_FALSE);
    glGetProgramiv(program, GL_INFO_LOG_LENGTH, &value);
    EXPECT(value > 1);
    glDetachShader(program, shader);
    NO_ERROR();

    // The program: attributes bound, linked, reflected.
    GLuint vs = compiled(GL_VERTEX_SHADER, vertex_text);
    GLuint fs = compiled(GL_FRAGMENT_SHADER, fragment_text);
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 3, "position");
    glBindAttribLocation(program, 2, "gl_Vertex");
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glBindAttribLocation(program, 16, "coord");
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &value);
    if (!value) {
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        return 1;
    }
    glGetProgramiv(program, GL_ATTACHED_SHADERS, &value);
    EXPECT(value == 2);
    GLuint attached[4] = {0, 0, 0, 0};
    GLsizei count = 0;
    glGetAttachedShaders(program, 4, &count, attached);
    EXPECT(count == 2 && ((attached[0] == vs && attached[1] == fs) || (attached[0] == fs && attached[1] == vs)));
    EXPECT(glGetAttribLocation(program, "position") == 3);
    GLint coord = glGetAttribLocation(program, "coord");
    EXPECT(coord >= 0 && coord < 16 && coord != 3);
    EXPECT(glGetAttribLocation(program, "nope") == -1);
    glGetProgramiv(program, GL_ACTIVE_ATTRIBUTES, &value);
    EXPECT(value == 2);
    glGetProgramiv(program, GL_ACTIVE_ATTRIBUTE_MAX_LENGTH, &value);
    EXPECT(value == (GLint)strlen("position") + 1);
    int found_position = 0;
    for (GLuint k = 0; k < 2; k++) {
        GLint size = 0;
        GLenum type = 0;
        glGetActiveAttrib(program, k, sizeof text, &length, &size, &type, text);
        if (strcmp(text, "position") == 0) { found_position = 1; EXPECT(type == GL_FLOAT_VEC4 && size == 1 && length == 8); }
        else EXPECT(strcmp(text, "coord") == 0 && type == GL_FLOAT_VEC2);
    }
    EXPECT(found_position);
    glGetActiveAttrib(program, 2, sizeof text, &length, NULL, NULL, text);
    EXPECT(glGetError() == GL_INVALID_VALUE);

    // Uniforms: every active one reflected, locations by GL's names.
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &value);
    GLint uniforms = value;
    EXPECT(uniforms >= 7);
    int seen_weights = 0, seen_member = 0;
    for (GLint k = 0; k < uniforms; k++) {
        GLint size = 0;
        GLenum type = 0;
        glGetActiveUniform(program, (GLuint)k, sizeof text, &length, &size, &type, text);
        if (strcmp(text, "weights[0]") == 0) { seen_weights = 1; EXPECT(size == 4 && type == GL_FLOAT); }
        if (strcmp(text, "s[1].a") == 0) { seen_member = 1; EXPECT(size == 1 && type == GL_FLOAT_VEC3); }
        if (strcmp(text, "tex") == 0) EXPECT(type == GL_SAMPLER_2D);
        if (strcmp(text, "m") == 0) EXPECT(type == GL_FLOAT_MAT3);
    }
    EXPECT(seen_weights && seen_member);
    GLint tint = glGetUniformLocation(program, "tint");
    GLint m = glGetUniformLocation(program, "m");
    GLint weights = glGetUniformLocation(program, "weights");
    GLint member = glGetUniformLocation(program, "s[1].a");
    GLint member_b = glGetUniformLocation(program, "s[0].b");
    GLint bool_flag = glGetUniformLocation(program, "flag");
    GLint n = glGetUniformLocation(program, "n");
    GLint tex = glGetUniformLocation(program, "tex");
    EXPECT(tint >= 0 && m >= 0 && weights >= 0 && member >= 0 && member_b >= 0 && bool_flag >= 0 && n >= 0 && tex >= 0);
    EXPECT(glGetUniformLocation(program, "weights[0]") == weights);
    EXPECT(glGetUniformLocation(program, "weights[2]") == weights + 2);
    EXPECT(glGetUniformLocation(program, "weights[4]") == -1);
    EXPECT(glGetUniformLocation(program, "weights[02]") == -1);
    EXPECT(glGetUniformLocation(program, "tint[0]") == tint);
    EXPECT(glGetUniformLocation(program, "tint[1]") == -1);
    EXPECT(glGetUniformLocation(program, "nope") == -1);
    NO_ERROR();

    // Values: none current is an error; then each form, read back.
    glUniform4f(tint, 1, 2, 3, 4);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glUseProgram(program);
    glGetIntegerv(GL_CURRENT_PROGRAM, &value);
    EXPECT(value == (GLint)program);
    GLfloat f[16];
    GLint i[4];
    glGetUniformfv(program, tint, f);
    EXPECT(f[0] == 0 && f[3] == 0);                  // uniforms start at zero
    glUniform4f(tint, 0.25f, 0.5f, 0.75f, 1);
    glGetUniformfv(program, tint, f);
    EXPECT(f[0] == 0.25f && f[1] == 0.5f && f[2] == 0.75f && f[3] == 1);
    const GLfloat matrix[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    glUniformMatrix3fv(m, 1, GL_FALSE, matrix);
    glGetUniformfv(program, m, f);
    for (int k = 0; k < 9; k++) EXPECT(f[k] == matrix[k]);
    glUniformMatrix3fv(m, 1, GL_TRUE, matrix);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    const GLfloat three[3] = {10, 20, 30};
    glUniform1fv(weights + 1, 3, three);
    glUniform1fv(weights + 3, 2, three);             // past the end: the rest is ignored
    NO_ERROR();
    glGetUniformfv(program, weights, f);
    EXPECT(f[0] == 0);
    glGetUniformfv(program, weights + 1, f);
    EXPECT(f[0] == 10);
    glGetUniformfv(program, weights + 2, f);
    EXPECT(f[0] == 20);
    glGetUniformfv(program, weights + 3, f);
    EXPECT(f[0] == 10);
    glUniform3f(member, 7, 8, 9);
    glUniform1f(member_b, 6);
    glGetUniformfv(program, member, f);
    EXPECT(f[0] == 7 && f[1] == 8 && f[2] == 9);
    glGetUniformfv(program, member_b, f);
    EXPECT(f[0] == 6);
    glUniform1i(bool_flag, 2);
    glGetUniformiv(program, bool_flag, i);
    EXPECT(i[0] == 1);
    glUniform1f(bool_flag, 0.0f);
    glGetUniformiv(program, bool_flag, i);
    EXPECT(i[0] == 0);
    glUniform2i(n, -3, 5);
    glGetUniformiv(program, n, i);
    EXPECT(i[0] == -3 && i[1] == 5);
    glGetUniformfv(program, n, f);
    EXPECT(f[0] == -3 && f[1] == 5);
    glUniform1i(tex, 5);
    glGetUniformiv(program, tex, i);
    EXPECT(i[0] == 5);
    NO_ERROR();
    // Forms that do not fit the type, a count on a scalar, a unit past the last.
    glUniform2f(n, 1, 2);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glUniform1f(tex, 1);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glUniform3f(tint, 1, 2, 3);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glUniform4i(tint, 1, 2, 3, 4);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    const GLfloat eight[8] = {0};
    glUniform4fv(tint, 2, eight);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glUniform1i(tex, 99);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glUniform4f(-1, 1, 2, 3, 4);                     // location -1 is ignored
    NO_ERROR();
    glUniform4f(1000, 1, 2, 3, 4);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glGetUniformiv(program, tex, i);
    EXPECT(i[0] == 5);

    // A failed relink: the status false, the log says why, and the current executable stays (its
    // uniforms still set); queries need a successful link.
    GLuint mismatched = compiled(GL_FRAGMENT_SHADER, "precision mediump float;\nvarying vec3 v_coord;\nvoid main() { gl_FragColor = vec4(v_coord, 1.0); }\n");
    glDetachShader(program, fs);
    glAttachShader(program, mismatched);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &value);
    EXPECT(value == GL_FALSE);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    EXPECT(strlen(log) > 0);
    glUniform4f(tint, 1, 1, 1, 1);
    NO_ERROR();
    glGetUniformLocation(program, "tint");
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glDetachShader(program, mismatched);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &value);
    EXPECT(value == GL_TRUE);
    glGetUniformfv(program, glGetUniformLocation(program, "tint"), f);
    EXPECT(f[0] == 0);                               // a new executable's uniforms start at zero
    glValidateProgram(program);
    glGetProgramiv(program, GL_VALIDATE_STATUS, &value);
    EXPECT(value == GL_TRUE);

    // Samplers indexed by a loop (GLSL ES 1.00's constant-index-expressions) link (gl_es32_shader5 checks such a draw).
    GLuint indexed = glCreateProgram();
    GLuint plain = compiled(GL_VERTEX_SHADER, "attribute vec4 p;\nvoid main() { gl_Position = p; }\n");
    GLuint looped = compiled(GL_FRAGMENT_SHADER, "precision mediump float;\nuniform sampler2D s[2];\nvoid main() {\n"
        "    vec4 c = vec4(0.0);\n    for (int i = 0; i < 2; i++) c += texture2D(s[i], vec2(0.5));\n    gl_FragColor = c;\n}\n");
    glAttachShader(indexed, plain);
    glAttachShader(indexed, looped);
    glLinkProgram(indexed);
    glGetProgramiv(indexed, GL_LINK_STATUS, &value);
    EXPECT(value == GL_TRUE);
    glDeleteProgram(indexed);
    glDeleteShader(plain);
    glDeleteShader(looped);
    EXPECT(!glIsProgram(indexed) && !glIsShader(plain));

    // Deletion: an attached shader is marked and goes when detached; the current program goes when no
    // longer current.
    glDeleteShader(mismatched);
    EXPECT(!glIsShader(mismatched));                 // attached to nothing: gone at once
    glDeleteShader(vs);
    EXPECT(glIsShader(vs));
    glGetShaderiv(vs, GL_DELETE_STATUS, &value);
    EXPECT(value == GL_TRUE);
    glDetachShader(program, vs);
    EXPECT(!glIsShader(vs));
    glDeleteProgram(program);
    EXPECT(glIsProgram(program));
    glGetProgramiv(program, GL_DELETE_STATUS, &value);
    EXPECT(value == GL_TRUE);
    glUniform4f(tint, 0, 0, 0, 0);                    // still current: still in use
    NO_ERROR();

    // Shared with a context made sharing this one.
    EGLContext sharing = eglCreateContext(display, NULL, context, es2);
    EXPECT(sharing != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, sharing));
    EXPECT(glIsProgram(program) && glIsShader(fs));
    glUseProgram(program);
    glGetUniformiv(program, tex, i);
    EXPECT(i[0] == 0);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
    glUseProgram(0);
    EXPECT(glIsProgram(program));                    // still current in the other context
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, sharing));
    glUseProgram(0);
    EXPECT(!glIsProgram(program));
    EXPECT(glIsShader(fs));                          // detached when the program went; not deleted
    glDeleteShader(fs);
    glDeleteShader(shader);
    glDeleteShader(broken);
    EXPECT(!glIsShader(fs) && !glIsShader(shader));
    NO_ERROR();
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, sharing) && eglDestroyContext(display, context) && eglTerminate(display));
    printf("gl programs: ok\n");
    return 0;
}
