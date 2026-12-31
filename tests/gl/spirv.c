// SPIR-V shaders (GL 4.6): modules built from tests/gl/spirv's sources by
//   glslangValidator -G --target-env opengl -e main -o NAME.spv NAME   (shade.frag: -e shade --source-entrypoint main)
// specialized, linked and run in every kind of program, what GL refuses, and the queries that show no names.
#include <math.h>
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
#define GL_SHADER_BINARY_FORMAT_SPIR_V 0x9551
#define GL_SPIR_V_BINARY 0x9552
#define GL_SPIR_V_EXTENSIONS 0x9553
#define GL_NUM_SPIR_V_EXTENSIONS 0x9554
#define SIZE 32
typedef void (*specialize_proc)(GLuint, const GLchar *, GLuint, const GLuint *, const GLuint *);
static specialize_proc glSpecializeShader;
static int metal;
static const char *directory = "tests/gl/spirv";    // (tests run from the project's directory)

static GLint shader_value(GLuint shader, GLenum name) {
    GLint value = -1;
    glGetShaderiv(shader, name, &value);
    return value;
}

static GLint program_value(GLuint program, GLenum name) {
    GLint value = -1;
    glGetProgramiv(program, name, &value);
    NO_ERROR();
    return value;
}

// A module's file, of `*size` bytes.
static void *module_of(const char *name, GLsizei *size) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.spv", directory, name);
    FILE *file = fopen(path, "rb");
    if (!file) { fprintf(stderr, "%s cannot be read\n", path); exit(1); }
    void *bytes = malloc(65536);
    *size = (GLsizei)fread(bytes, 1, 65536, file);
    fclose(file);
    return bytes;
}

static GLuint loaded(GLenum kind, const char *name) {
    GLsizei size = 0;
    void *bytes = module_of(name, &size);
    GLuint shader = glCreateShader(kind);
    glShaderBinary(1, &shader, GL_SHADER_BINARY_FORMAT_SPIR_V, bytes, size);
    free(bytes);
    NO_ERROR();
    return shader;
}

static GLuint specialized(GLenum kind, const char *name, const char *entry, GLuint count, const GLuint *ids, const GLuint *values) {
    GLuint shader = loaded(kind, name);
    glSpecializeShader(shader, entry, count, ids, values);
    NO_ERROR();
    char log[4096] = "";
    glGetShaderInfoLog(shader, sizeof log, NULL, log);
    if (!shader_value(shader, GL_COMPILE_STATUS)) { fprintf(stderr, "%s was not specialized: %s\n", name, log); exit(1); }
    return shader;
}

static GLuint linked(const GLuint *shaders, int count) {
    GLuint program = glCreateProgram();
    for (int k = 0; k < count; k++) glAttachShader(program, shaders[k]);
    glLinkProgram(program);
    char log[4096] = "";
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    if (!program_value(program, GL_LINK_STATUS)) { fprintf(stderr, "link failed: %s\n", log); exit(1); }
    return program;
}

static int links(GLuint a, GLuint b) {
    GLuint program = glCreateProgram();
    glAttachShader(program, a);
    glAttachShader(program, b);
    glLinkProgram(program);
    int made = program_value(program, GL_LINK_STATUS);
    glDeleteProgram(program);
    return made;
}

static void pixel_is(int x, int y, int r, int g, int b, int a, int line) {
    uint8_t p[4];
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    if (abs(p[0] - r) > 1 || abs(p[1] - g) > 1 || abs(p[2] - b) > 1 || abs(p[3] - a) > 1) {
        fprintf(stderr, "line %d: pixel %d, %d is %d %d %d %d, expected %d %d %d %d\n", line, x, y, p[0], p[1], p[2], p[3], r, g, b, a);
        exit(1);
    }
}

static GLuint bits(float value) { GLuint word; memcpy(&word, &value, 4); return word; }

// What the commands refuse, and a shader's states.
static void states(void) {
    GLint value = 0;
    glGetIntegerv(GL_NUM_SHADER_BINARY_FORMATS, &value);
    EXPECT(value == 1);
    glGetIntegerv(GL_SHADER_BINARY_FORMATS, &value);
    EXPECT(value == GL_SHADER_BINARY_FORMAT_SPIR_V);
    glGetIntegerv(GL_NUM_SPIR_V_EXTENSIONS, &value);
    EXPECT(value > 0 && !strncmp((const char *)glGetStringi(GL_SPIR_V_EXTENSIONS, 0), "SPV_", 4));
    NO_ERROR();
    glGetStringi(GL_SPIR_V_EXTENSIONS, (GLuint)value);
    ERROR_IS(GL_INVALID_VALUE);

    GLsizei size = 0;
    void *module = module_of("shade.vert", &size);
    // One module for two shaders of a call.
    GLuint pair[2] = {glCreateShader(GL_VERTEX_SHADER), glCreateShader(GL_VERTEX_SHADER)};
    glShaderBinary(2, pair, 0x1234, module, size);
    ERROR_IS(GL_INVALID_ENUM);
    glShaderBinary(2, pair, GL_SHADER_BINARY_FORMAT_SPIR_V, "no module, though of 24.", 24);
    ERROR_IS(GL_INVALID_VALUE);
    GLuint program = glCreateProgram();
    glShaderBinary(1, &program, GL_SHADER_BINARY_FORMAT_SPIR_V, module, size);
    ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(shader_value(pair[0], GL_SPIR_V_BINARY) == 0);
    glSpecializeShader(pair[0], "main", 0, NULL, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glShaderBinary(2, pair, GL_SHADER_BINARY_FORMAT_SPIR_V, module, size);
    NO_ERROR();
    for (int k = 0; k < 2; k++) EXPECT(shader_value(pair[k], GL_SPIR_V_BINARY) == 1 && shader_value(pair[k], GL_COMPILE_STATUS) == 0);
    EXPECT(shader_value(pair[0], GL_SHADER_SOURCE_LENGTH) == 0);
    glCompileShader(pair[0]);
    ERROR_IS(GL_INVALID_OPERATION);
    glSpecializeShader(program, "main", 0, NULL, NULL);
    ERROR_IS(GL_INVALID_OPERATION);
    glSpecializeShader(9999, "main", 0, NULL, NULL);
    ERROR_IS(GL_INVALID_VALUE);
    glSpecializeShader(pair[0], "other", 0, NULL, NULL);
    ERROR_IS(GL_INVALID_VALUE);
    const GLuint unknown = 8, value_of = 1;
    glSpecializeShader(pair[0], "main", 1, &unknown, &value_of);
    ERROR_IS(GL_INVALID_VALUE);
    EXPECT(shader_value(pair[0], GL_COMPILE_STATUS) == 0);
    glSpecializeShader(pair[0], "main", 0, NULL, NULL);
    NO_ERROR();
    EXPECT(shader_value(pair[0], GL_COMPILE_STATUS) == 1);
    glSpecializeShader(pair[0], "main", 0, NULL, NULL);
    ERROR_IS(GL_INVALID_OPERATION);

    // A program takes no shader yet to be specialized, and none of GLSL beside one of SPIR-V.
    GLuint fragment = specialized(GL_FRAGMENT_SHADER, "shade.frag", "shade", 0, NULL, NULL);
    EXPECT(links(pair[0], fragment) && !links(pair[1], fragment));
    const char *text = "#version 460 core\nlayout(location = 0) in vec4 color; out vec4 o; void main() { o = color; }";
    GLuint source = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(source, 1, &text, NULL);
    glCompileShader(source);
    EXPECT(shader_value(source, GL_COMPILE_STATUS) == 1 && !links(pair[0], source));
    // A source takes the module's place, and a module the source's.
    glShaderSource(fragment, 1, &text, NULL);
    EXPECT(shader_value(fragment, GL_SPIR_V_BINARY) == 0 && shader_value(fragment, GL_SHADER_SOURCE_LENGTH) == (GLint)strlen(text) + 1);
    glCompileShader(fragment);
    EXPECT(shader_value(fragment, GL_COMPILE_STATUS) == 1);
    glShaderBinary(1, &pair[0], GL_SHADER_BINARY_FORMAT_SPIR_V, module, size);
    EXPECT(shader_value(pair[0], GL_COMPILE_STATUS) == 0);
    free(module);
    NO_ERROR();
}

// A 1x1 texture.
static GLuint texel(int unit, int r, int g, int b, int a) {
    const uint8_t bytes[4] = {(uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)a};
    GLuint texture;
    glGenTextures(1, &texture);
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    return texture;
}

// A vertex and a fragment stage: constants, uniforms by location, a block and samplers by binding, and declared captures.
static void drawing(void) {
    const GLuint vertex_ids[2] = {9, 7}, vertex_values[2] = {0, bits(0.0f)}, steps = 1, two = 2;
    GLuint shaders[2] = {specialized(GL_VERTEX_SHADER, "shade.vert", "main", 2, vertex_ids, vertex_values),
        specialized(GL_FRAGMENT_SHADER, "shade.frag", "shade", 1, &steps, &two)};
    GLuint program = linked(shaders, 2);
    glUseProgram(program);
    // colors[1]'s columns times the block's shares, and its bias: (0.125, 0.25, 0.25, 0).
    const GLfloat columns[8] = {0.25f, 0, 0, 0, 0, 0.5f, 0, 0};
    glUniformMatrix2x4fv(1, 1, GL_FALSE, columns);
    const GLfloat block[12] = {0, 0, 0.25f, 0, 0.5f, 0, 0, 0, 0.5f, 0, 0, 0};
    GLuint buffers[2];
    glGenBuffers(2, buffers);
    glBindBufferBase(GL_UNIFORM_BUFFER, 3, buffers[0]);
    glBufferData(GL_UNIFORM_BUFFER, sizeof block, block, GL_STATIC_DRAW);
    glUniform1i(10, 2);
    NO_ERROR();
    texel(2, 0, 0, 51, 0);
    texel(4, 51, 0, 0, 255);
    glVertexAttrib4f(2, 0.5f, 1, 2, 4);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (metal) {
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1]);
        glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 96, NULL, GL_STATIC_READ);
        glBeginTransformFeedback(GL_TRIANGLES);
    }
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (metal) glEndTransformFeedback();
    NO_ERROR();
    // Two steps of an eighth, 15 / 60 and the two texels on that color, right of the middle.
    pixel_is(SIZE * 3 / 4, SIZE / 2, 147, 128, 115, 255, __LINE__);
    pixel_is(SIZE / 4, SIZE / 2, 0, 0, 0, 255, __LINE__);
    if (metal) {
        const GLfloat *caught = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 96, GL_MAP_READ_BIT);
        const GLfloat wanted[24] = {0, -1, 0, 1, 0.5f, 1, 2, 4, 3, -1, 0, 1, 1, 2, 4, 8, 0, 3, 0, 1, 1.5f, 3, 6, 12};
        EXPECT(caught);
        for (int k = 0; k < 24; k++) if (caught[k] != wanted[k]) { fprintf(stderr, "captured %d is %g, expected %g\n", k, caught[k], wanted[k]); exit(1); }
        glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    }

    // No names: lengths of one (the NUL) and nothing found, while indices, types and locations answer.
    EXPECT(program_value(program, GL_ACTIVE_UNIFORMS) >= 4 && program_value(program, GL_ACTIVE_UNIFORM_MAX_LENGTH) == 1);
    EXPECT(program_value(program, GL_ACTIVE_ATTRIBUTES) >= 1 && program_value(program, GL_ACTIVE_ATTRIBUTE_MAX_LENGTH) == 1);
    EXPECT(program_value(program, GL_ACTIVE_UNIFORM_BLOCKS) == 1 && program_value(program, GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH) == 1);
    EXPECT(program_value(program, GL_TRANSFORM_FEEDBACK_VARYING_MAX_LENGTH) == (metal ? 1 : program_value(program, GL_TRANSFORM_FEEDBACK_VARYINGS) ? 1 : 0));
    char name[16] = "unwritten";
    GLsizei length = 7;
    GLint count = 0;
    GLenum type = 0;
    glGetActiveUniform(program, 0, sizeof name, &length, &count, &type, name);
    EXPECT(length == 0 && name[0] == 0 && count > 0 && type != 0);
    EXPECT(glGetUniformLocation(program, "colors") == -1 && glGetUniformLocation(program, "tz_u0") == -1);
    EXPECT(glGetAttribLocation(program, "tz_i2") == -1 && glGetFragDataLocation(program, "tz_o0") == -1);
    EXPECT(glGetUniformBlockIndex(program, "tz_B3") == GL_INVALID_INDEX);
    EXPECT(glGetProgramResourceIndex(program, GL_UNIFORM, "tz_u0") == GL_INVALID_INDEX);
    EXPECT(glGetProgramResourceLocation(program, GL_UNIFORM, "tz_u0") == -1);
    const GLenum asked[2] = {GL_NAME_LENGTH, GL_LOCATION};
    GLint got[2] = {0};
    glGetProgramResourceiv(program, GL_PROGRAM_INPUT, 0, 2, asked, 2, NULL, got);
    EXPECT(got[0] == 1);
    const GLenum binding = GL_BUFFER_BINDING;
    glGetProgramResourceiv(program, GL_UNIFORM_BLOCK, 0, 1, &binding, 1, NULL, got);
    EXPECT(got[0] == 3);
    NO_ERROR();

    // The other values of a boolean and a number, of the same module.
    const GLuint turned_values[2] = {1, bits(-1.0f)};
    shaders[0] = specialized(GL_VERTEX_SHADER, "shade.vert", "main", 2, vertex_ids, turned_values);
    GLuint turned = linked(shaders, 2);
    glUseProgram(turned);
    glUniformMatrix2x4fv(1, 1, GL_FALSE, columns);
    glUniform1i(10, 2);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    pixel_is(SIZE / 4, SIZE / 2, 147, 128, 115, 255, __LINE__);
    NO_ERROR();
}

// A kernel: a workgroup's specialized size, ten storage blocks and ten images indexed by a loop, and an atomic counter.
static void kernel(void) {
    enum { WIDTH = 8 };
    const GLuint ids[2] = {5, 6}, values[2] = {WIDTH, 3};
    GLuint shader = specialized(GL_COMPUTE_SHADER, "store.comp", "main", 2, ids, values);
    GLuint program = linked(&shader, 1);
    GLint size[3] = {0};
    glGetProgramiv(program, GL_COMPUTE_WORK_GROUP_SIZE, size);
    EXPECT(size[0] == WIDTH && size[1] == 1 && size[2] == 1);
    glUseProgram(program);
    GLuint textures[10], buffers[11];
    glGenTextures(10, textures);
    glGenBuffers(11, buffers);
    for (GLuint k = 0; k < 10; k++) {
        GLuint texels[2 * WIDTH] = {0};
        for (GLuint n = 0; n < WIDTH; n++) texels[n] = 1000 * k + 7 * n;
        glBindTexture(GL_TEXTURE_2D, textures[k]);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, WIDTH, 2);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, WIDTH, 2, GL_RED_INTEGER, GL_UNSIGNED_INT, texels);
        glBindImageTexture(k, textures[k], 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
        glUniform1i((GLint)k, (GLint)k);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2 + k, buffers[k]);
        glBufferData(GL_SHADER_STORAGE_BUFFER, WIDTH * 4, NULL, GL_STATIC_READ);
    }
    const GLuint zeros[2] = {5, 40};
    glBindBufferBase(GL_ATOMIC_COUNTER_BUFFER, 0, buffers[10]);
    glBufferData(GL_ATOMIC_COUNTER_BUFFER, sizeof zeros, zeros, GL_STATIC_READ);
    glDispatchCompute(1, 1, 1);
    glMemoryBarrier(GL_ALL_BARRIER_BITS);
    NO_ERROR();
    GLuint framebuffer;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    for (GLuint k = 0; k < 10; k++) {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffers[k]);
        const GLuint *numbers = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, WIDTH * 4, GL_MAP_READ_BIT);
        EXPECT(numbers);
        for (GLuint n = 0; n < WIDTH; n++) EXPECT(numbers[n] == (1000 * k + 7 * n) * 3 + k);
        glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
        GLuint row[WIDTH];
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[k], 0);
        glReadPixels(0, 1, WIDTH, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, row);
        for (GLuint n = 0; n < WIDTH; n++) EXPECT(row[n] == n + k * 100);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    const GLuint *counted = glMapBufferRange(GL_ATOMIC_COUNTER_BUFFER, 0, 8, GL_MAP_READ_BIT);
    EXPECT(counted && counted[0] == 5 && counted[1] == 40 + WIDTH);
    glUnmapBuffer(GL_ATOMIC_COUNTER_BUFFER);
    NO_ERROR();
}

// Every stage before the fragment one: a square of 4 by 4, colored by its place; then without the geometry stage's third channel.
static void stages(void) {
    if (!metal) return;       // (Host Vulkan has no tessellation or geometry stage.)
    const GLuint id = 0, level = bits(4.0f);
    GLuint shaders[5] = {specialized(GL_VERTEX_SHADER, "patch.vert", "main", 0, NULL, NULL), specialized(GL_TESS_CONTROL_SHADER, "patch.tesc", "main", 1, &id, &level),
        specialized(GL_TESS_EVALUATION_SHADER, "patch.tese", "main", 0, NULL, NULL), specialized(GL_GEOMETRY_SHADER, "patch.geom", "main", 0, NULL, NULL),
        specialized(GL_FRAGMENT_SHADER, "patch.frag", "main", 0, NULL, NULL)};
    GLuint program = linked(shaders, 5);
    EXPECT(program_value(program, GL_TESS_CONTROL_OUTPUT_VERTICES) == 4 && program_value(program, GL_GEOMETRY_VERTICES_OUT) == 3);
    glUseProgram(program);
    glPatchParameteri(GL_PATCH_VERTICES, 4);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint query, primitives = 0;
    glGenQueries(1, &query);
    glBeginQuery(GL_PRIMITIVES_GENERATED, query);
    glDrawArrays(GL_PATCHES, 0, 4);
    glEndQuery(GL_PRIMITIVES_GENERATED);
    for (int k = 0; k < 4; k++) {
        int x = k * 9 + 2, y = 29 - k * 7;
        pixel_is(x, y, (int)lroundf((x + 0.5f) * 255 / SIZE), (int)lroundf((y + 0.5f) * 255 / SIZE), 64, 255, __LINE__);
    }
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &primitives);
    EXPECT(primitives == 32);
    NO_ERROR();
}

int main(int argc, char **argv) {
    const char *target = getenv("TEZHIP_GL_TARGET");
    metal = !(target && strcmp(target, "vulkan") == 0);
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 6, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glSpecializeShader = (specialize_proc)eglGetProcAddress("glSpecializeShader");
    EXPECT(glSpecializeShader && eglGetProcAddress("glSpecializeShaderARB"));
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glViewport(0, 0, SIZE, SIZE);
    void (*const parts[])(void) = {states, drawing, kernel, stages};
    for (int k = 0; k < (int)(sizeof parts / sizeof parts[0]); k++) if (argc < 2 || atoi(argv[1]) == k) parts[k]();
    eglTerminate(display);
    puts("gl_spirv: ok");
    return 0;
}
