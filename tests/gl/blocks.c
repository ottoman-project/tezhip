// Tezhip's uniform blocks and ES 3.0's uniforms, in ES 3.0 and GL 3.3 core contexts,
// every pixel checked against values computed here: unsigned uniforms and their getters, non-square matrices set
// transposed, blocks of a vertex and a fragment stage and an array of blocks read from ranges of two buffers at binding
// points glUniformBlockBinding names (a set of dynamic uniform buffers), the ranges moved and a buffer rewritten between
// draws, a lone block (a uniform view at an offset), eight blocks (plain buffers), an unbound binding point (zeros);
// the blocks' reflection, the binding queries and limits, and the errors.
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
#define W 4
#define H 4

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

static void check(uint32_t color, int line) {
    uint32_t got[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum e = glGetError();
    if (e != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, e); exit(1); }
    for (int i = 0; i < W * H; i++)
        if (got[i] != color) { fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % W, i / W, got[i], color); exit(1); }
}

static GLuint program_of(const char *vs_text, const char *fs_text) {
    const char *texts[2] = {vs_text, fs_text};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "corner");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    return program;
}

// A unit quad (a strip) the vertex stages place.
static void quad(void) {
    static const float corners[8] = {0, 0, 1, 0, 0, 1, 1, 1};
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
}

static void draw(void) {
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

// The vertex stage reads Transform; the fragment stage Colors and an array of two Lights, unsigned uniforms and a
// transposed 3x2 matrix. Red: tint.r + (skew * (1, 2)).x; green: the lights' green and (turn * (1, 1, 1)).x; blue:
// bits[pick.x] + pick.y; alpha: tint.a + (turn * (1, 1, 1)).y.
static const char *main_vertex =
    "#version 300 es\n"
    "in vec2 corner;\n"
    "uniform Transform { vec2 offset; float scale; };\n"
    "void main() { gl_Position = vec4(corner * scale + offset, 0.0, 1.0); }\n";
static const char *main_fragment =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(std140) uniform Colors { vec4 tint; uvec4 bits; mat2x3 skew; };\n"
    "uniform Lights { vec4 color; } lights[2];\n"
    "uniform uvec2 pick;\n"
    "uniform mat3x2 turn;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    vec3 s = skew * vec2(1.0, 2.0);\n"
    "    vec2 t = turn * vec3(1.0);\n"
    "    uint b = bits[pick.x] + pick.y;\n"
    "    color = vec4(tint.r + s.x, lights[0].color.g + lights[1].color.g + t.x, float(b) / 255.0, tint.a + t.y);\n"
    "}\n";

static const char *plain_vertex =
    "#version 300 es\n"
    "in vec2 corner;\n"
    "void main() { gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0); }\n";
// One block (a uniform view of its range).
static const char *lone_fragment =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform Only { vec4 c; };\n"
    "out vec4 color;\n"
    "void main() { color = c; }\n";
// Eight blocks, past the dynamic ones: their colors summed.
static const char *eight_fragment =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform B0 { vec4 v; } b0; uniform B1 { vec4 v; } b1; uniform B2 { vec4 v; } b2; uniform B3 { vec4 v; } b3;\n"
    "uniform B4 { vec4 v; } b4; uniform B5 { vec4 v; } b5; uniform B6 { vec4 v; } b6; uniform B7 { vec4 v; } b7;\n"
    "out vec4 color;\n"
    "void main() { color = b0.v + b1.v + b2.v + b3.v + b4.v + b5.v + b6.v + b7.v; }\n";

static void put4(float *at, float a, float b, float c, float d) { at[0] = a / 255; at[1] = b / 255; at[2] = c / 255; at[3] = d / 255; }

static GLuint block(GLuint program, const char *name) {
    GLuint index = glGetUniformBlockIndex(program, name);
    EXPECT(index != GL_INVALID_INDEX);
    return index;
}

static void es3(void) {
    // Limits and the empty bindings.
    GLint value = 0;
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &value); EXPECT(value == 84);
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &value); EXPECT(value == 256);
    glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &value); EXPECT(value == 16384);
    glGetIntegerv(GL_MAX_COMBINED_UNIFORM_BLOCKS, &value); EXPECT(value == 28);
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_BLOCKS, &value); EXPECT(value == 14);
    GLint64 wide = 0;
    glGetInteger64v(GL_MAX_UNIFORM_BLOCK_SIZE, &wide); EXPECT(wide == 16384);
    NO_ERROR();

    GLuint program = program_of(main_vertex, main_fragment);
    glUseProgram(program);
    quad();

    // Reflection: four blocks (the array's elements apart), members without locations, their std140 layout.
    glGetProgramiv(program, GL_ACTIVE_UNIFORM_BLOCKS, &value); EXPECT(value == 4);
    glGetProgramiv(program, GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH, &value); EXPECT(value == (GLint)strlen("Transform") + 1);
    GLuint transform = block(program, "Transform"), colors = block(program, "Colors"), light0 = block(program, "Lights[0]"), light1 = block(program, "Lights[1]");
    EXPECT(glGetUniformBlockIndex(program, "Lights") == GL_INVALID_INDEX && glGetUniformBlockIndex(program, "Nothing") == GL_INVALID_INDEX);
    glGetActiveUniformBlockiv(program, colors, GL_UNIFORM_BLOCK_DATA_SIZE, &value); EXPECT(value == 64);
    glGetActiveUniformBlockiv(program, colors, GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS, &value); EXPECT(value == 3);
    glGetActiveUniformBlockiv(program, colors, GL_UNIFORM_BLOCK_REFERENCED_BY_FRAGMENT_SHADER, &value); EXPECT(value == 1);
    glGetActiveUniformBlockiv(program, colors, GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER, &value); EXPECT(value == 0);
    glGetActiveUniformBlockiv(program, transform, GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER, &value); EXPECT(value == 1);
    glGetActiveUniformBlockiv(program, light1, GL_UNIFORM_BLOCK_DATA_SIZE, &value); EXPECT(value == 16);
    char name[32];
    GLsizei length = 0;
    glGetActiveUniformBlockName(program, light1, sizeof name, &length, name);
    EXPECT(length == 9 && strcmp(name, "Lights[1]") == 0);
    GLint members[3] = {-1, -1, -1};
    glGetActiveUniformBlockiv(program, colors, GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES, members);
    const char *names[4] = {"tint", "bits", "skew", "Lights.color"};
    GLuint indices[4];
    glGetUniformIndices(program, 4, names, indices);
    for (int k = 0; k < 3; k++) EXPECT((GLint)indices[k] == members[k]);
    GLint offsets[4], strides[4], blocks[4];
    glGetActiveUniformsiv(program, 4, indices, GL_UNIFORM_OFFSET, offsets);
    glGetActiveUniformsiv(program, 4, indices, GL_UNIFORM_MATRIX_STRIDE, strides);
    glGetActiveUniformsiv(program, 4, indices, GL_UNIFORM_BLOCK_INDEX, blocks);
    EXPECT(offsets[0] == 0 && offsets[1] == 16 && offsets[2] == 32 && offsets[3] == 0);
    EXPECT(strides[2] == 16 && strides[0] == 0);
    EXPECT(blocks[0] == (GLint)colors && blocks[3] == (GLint)light0);
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &value); EXPECT(value == 8);
    EXPECT(glGetUniformLocation(program, "tint") == -1 && glGetUniformLocation(program, "pick") >= 0);
    NO_ERROR();

    // The default block's unsigned and transposed uniforms, read back.
    GLint pick = glGetUniformLocation(program, "pick"), turn = glGetUniformLocation(program, "turn");
    glUniform2ui(pick, 2, 3);
    // Rows given (transposed): row 0 (1, 2, 3), row 1 (4, 5, 6), of 255.
    const float rows[6] = {1.f / 255, 2.f / 255, 3.f / 255, 4.f / 255, 5.f / 255, 6.f / 255};
    glUniformMatrix3x2fv(turn, 1, GL_TRUE, rows);
    NO_ERROR();
    GLuint picked[2] = {0, 0};
    glGetUniformuiv(program, pick, picked);
    EXPECT(picked[0] == 2 && picked[1] == 3);
    float columns[6];
    glGetUniformfv(program, turn, columns);
    EXPECT(columns[0] == rows[0] && columns[1] == rows[3] && columns[2] == rows[1] && columns[5] == rows[5]);
    glUniform2i(pick, 1, 1);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    glUniform2f(pick, 1, 1);
    EXPECT(glGetError() == GL_INVALID_OPERATION);

    // Buffer A: Colors at 0 and 768, the lights at 256 and 512; buffer T: Transform.
    float a[1024 / 4];
    memset(a, 0, sizeof a);
    put4(&a[0], 10, 0, 0, 200);                                  // tint
    const uint32_t bits[4] = {7, 77, 177, 250};
    memcpy(&a[4], bits, sizeof bits);
    put4(&a[8], 5, 0, 0, 0);                                     // skew's column 0 (x)
    put4(&a[12], 10, 0, 0, 0);                                   // column 1
    memcpy(&a[768 / 4], &a[0], 64);
    a[768 / 4] = 100.f / 255;                                    // the second tint's red
    put4(&a[256 / 4], 0, 20, 0, 0);
    put4(&a[512 / 4], 0, 40, 0, 0);
    GLuint buffers[3];
    glGenBuffers(3, buffers);
    glBindBuffer(GL_UNIFORM_BUFFER, buffers[0]);
    glBufferData(GL_UNIFORM_BUFFER, sizeof a, a, GL_DYNAMIC_DRAW);
    const float t[4] = {-1, -1, 2, 0};
    glBindBuffer(GL_UNIFORM_BUFFER, buffers[1]);
    glBufferData(GL_UNIFORM_BUFFER, sizeof t, t, GL_STATIC_DRAW);
    glUniformBlockBinding(program, transform, 5);
    glUniformBlockBinding(program, colors, 0);
    glUniformBlockBinding(program, light0, 1);
    glUniformBlockBinding(program, light1, 2);
    glBindBufferBase(GL_UNIFORM_BUFFER, 5, buffers[1]);
    glBindBufferRange(GL_UNIFORM_BUFFER, 0, buffers[0], 0, 64);
    glBindBufferRange(GL_UNIFORM_BUFFER, 1, buffers[0], 256, 16);
    glBindBufferRange(GL_UNIFORM_BUFFER, 2, buffers[0], 512, 16);
    NO_ERROR();
    glGetActiveUniformBlockiv(program, light1, GL_UNIFORM_BLOCK_BINDING, &value); EXPECT(value == 2);
    glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 2, &value); EXPECT(value == (GLint)buffers[0]);
    glGetInteger64i_v(GL_UNIFORM_BUFFER_START, 2, &wide); EXPECT(wide == 512);
    glGetInteger64i_v(GL_UNIFORM_BUFFER_SIZE, 5, &wide); EXPECT(wide == 0);
    glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &value); EXPECT(value == (GLint)buffers[0]);
    // red 10 + 5 + 2 * 10, green 20 + 40 + (1 + 2 + 3), blue 177 + 3, alpha 200 + (4 + 5 + 6).
    draw();
    check(rgba(35, 66, 180, 215), __LINE__);
    // Colors moved to its second range; a light rewritten in place.
    glBindBufferRange(GL_UNIFORM_BUFFER, 0, buffers[0], 768, 64);
    draw();
    check(rgba(125, 66, 180, 215), __LINE__);
    float light[4];
    put4(light, 0, 80, 0, 0);
    glBindBuffer(GL_UNIFORM_BUFFER, buffers[0]);
    glBufferSubData(GL_UNIFORM_BUFFER, 512, sizeof light, light);
    draw();
    check(rgba(125, 106, 180, 215), __LINE__);

    // A lone block at an offset (a uniform view); then its binding point unbound (zeros).
    GLuint lone = program_of(plain_vertex, lone_fragment);
    glUseProgram(lone);
    float only[128];
    memset(only, 0, sizeof only);
    put4(&only[64], 11, 22, 33, 44);
    GLuint lone_buffer = 0;
    glGenBuffers(1, &lone_buffer);
    glBindBuffer(GL_UNIFORM_BUFFER, lone_buffer);
    glBufferData(GL_UNIFORM_BUFFER, sizeof only, only, GL_STATIC_DRAW);
    glUniformBlockBinding(lone, block(lone, "Only"), 7);
    glBindBufferRange(GL_UNIFORM_BUFFER, 7, lone_buffer, 256, 16);
    draw();
    check(rgba(11, 22, 33, 44), __LINE__);
    glUniformBlockBinding(lone, block(lone, "Only"), 9);
    draw();
    check(rgba(0, 0, 0, 0), __LINE__);
    // The first program again, after another's draws: its bindings as they were.
    glUseProgram(program);
    draw();
    check(rgba(125, 106, 180, 215), __LINE__);

    // Eight blocks: their own binding points, ranges of buffer C (plain buffers, offsets in the set).
    GLuint eight = program_of(plain_vertex, eight_fragment);
    glUseProgram(eight);
    float c[8 * 64];
    memset(c, 0, sizeof c);
    for (int k = 0; k < 8; k++) put4(&c[k * 64], (float)(k + 1), (float)(2 * k), (float)(3 * k), 1);
    glBindBuffer(GL_UNIFORM_BUFFER, buffers[2]);
    glBufferData(GL_UNIFORM_BUFFER, sizeof c, c, GL_STATIC_DRAW);
    for (int k = 0; k < 8; k++) {
        char block_name[4] = {'B', (char)('0' + k), 0, 0};
        glUniformBlockBinding(eight, block(eight, block_name), (GLuint)(10 + k));
        glBindBufferRange(GL_UNIFORM_BUFFER, (GLuint)(10 + k), buffers[2], k * 256, 16);
    }
    draw();
    // red 1 + ... + 8, green 2 * (0 + ... + 7), blue 3 * 28, alpha 8.
    check(rgba(36, 56, 84, 8), __LINE__);

    glBindBufferRange(GL_UNIFORM_BUFFER, 0, buffers[0], 100, 16);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glBindBufferBase(GL_UNIFORM_BUFFER, 84, buffers[0]);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glBindBufferBase(GL_ARRAY_BUFFER, 0, buffers[0]);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glUniformBlockBinding(program, colors, 84);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glUniformBlockBinding(program, 4, 0);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glGetActiveUniformBlockiv(program, 4, GL_UNIFORM_BLOCK_DATA_SIZE, &value);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 84, &value);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    // Deleting a buffer unbinds it.
    glDeleteBuffers(1, &buffers[1]);
    glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, 5, &value);
    EXPECT(value == 0);
    NO_ERROR();
}

// GL 3.3 core: a block with an instance name, from a range.
static const char *core_vertex =
    "#version 330 core\n"
    "in vec2 corner;\n"
    "void main() { gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0); }\n";
static const char *core_fragment =
    "#version 330 core\n"
    "layout(std140) uniform Palette { vec4 dark; vec4 light; } palette;\n"
    "out vec4 color;\n"
    "void main() { color = palette.light - palette.dark; }\n";

static void core33(void) {
    // Desktop core draws with a vertex array object bound.
    GLuint vertex_array = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    GLint value = 0;
    glGetIntegerv(GL_MAX_COMBINED_UNIFORM_BLOCKS, &value); EXPECT(value == 42);
    GLuint program = program_of(core_vertex, core_fragment);
    glUseProgram(program);
    quad();
    float palette[64 + 8];
    memset(palette, 0, sizeof palette);
    put4(&palette[64], 10, 20, 30, 40);
    put4(&palette[68], 60, 80, 100, 120);
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_UNIFORM_BUFFER, buffer);
    glBufferData(GL_UNIFORM_BUFFER, sizeof palette, palette, GL_STATIC_DRAW);
    glUniformBlockBinding(program, block(program, "Palette"), 3);
    glBindBufferRange(GL_UNIFORM_BUFFER, 3, buffer, 256, 32);
    draw();
    check(rgba(50, 60, 70, 80), __LINE__);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                             EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);

    // An ES 2.0 context keeps ES 2.0's rules: no uniform buffer target.
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext old = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(old != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, old));
    glBindBuffer(GL_UNIFORM_BUFFER, 1);
    EXPECT(glGetError() == GL_INVALID_ENUM);

    const EGLint es3_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glViewport(0, 0, W, H);
    es3();

    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
    glViewport(0, 0, W, H);
    core33();

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_blocks: ok");
    return 0;
}
