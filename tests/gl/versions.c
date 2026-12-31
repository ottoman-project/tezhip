// Tezhip's GL context kinds: OpenGL ES 3.0 and OpenGL 3.3 core contexts through EGL_KHR_create_context,
// offered on Metal, and on host Vulkan with TEZHIP_GL_UNFINISHED=1 alone. Offered: the attributes EGL takes and refuses, each kind's
// strings and version queries, glGetStringi, a GLSL ES 3.00 program and a GLSL 3.30 one drawn (integers, shifts by
// signedness, a switch falling through, gl_VertexID, texelFetch, a placed input and a lone output; GLSL 1.50 too), every
// pixel checked against values computed here, and each kind refusing the other's shaders. Not offered: ES 2.0's EGL (ES
// 2.0 alone, OpenGL not bindable, EGL_KHR_create_context's attributes refused, ES 3.0's commands not found).
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

// Desktop OpenGL 3.2's queries (GL/glcorearb.h's; this test includes ES 3.0's header alone).
#ifndef GL_CONTEXT_PROFILE_MASK
#define GL_CONTEXT_PROFILE_MASK 0x9126
#endif
#ifndef GL_CONTEXT_CORE_PROFILE_BIT
#define GL_CONTEXT_CORE_PROFILE_BIT 0x00000001
#endif
#ifndef GL_CONTEXT_FLAGS
#define GL_CONTEXT_FLAGS 0x821E
#endif
#ifndef GL_CONTEXT_FLAG_FORWARD_COMPATIBLE_BIT
#define GL_CONTEXT_FLAG_FORWARD_COMPATIBLE_BIT 0x00000001
#endif

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define W 8
#define H 8

static EGLDisplay display;
static EGLConfig config;
static EGLSurface surface;

// eglCreateContext with `attributes`: the context, or EGL_NO_CONTEXT with `error` the error it set.
static EGLContext create(const EGLint *attributes, EGLContext share, EGLint error) {
    EGLContext context = eglCreateContext(display, config, share, attributes);
    if (error == EGL_SUCCESS) {
        if (context == EGL_NO_CONTEXT) { fprintf(stderr, "eglCreateContext failed: 0x%x\n", eglGetError()); exit(1); }
    } else {
        EGLint got = eglGetError();
        if (context != EGL_NO_CONTEXT || got != error) {
            fprintf(stderr, "eglCreateContext: 0x%x, expected 0x%x (attribute %x)\n", got, error, attributes ? attributes[0] : 0);
            exit(1);
        }
    }
    return context;
}

// A desktop request of the old state's: a compatibility context (compat_state.c).
static void old_state(const EGLint *attributes) {
    EXPECT(eglDestroyContext(display, create(attributes, EGL_NO_CONTEXT, EGL_SUCCESS)));
}

static GLuint shader_of(GLenum type, const char *text, int must_compile) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    GLint compiled = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled != must_compile) {
        char log[2048];
        glGetShaderInfoLog(shader, sizeof log, NULL, log);
        fprintf(stderr, "a shader %s:\n%s\n%s\n", must_compile ? "did not compile" : "compiled", text, log);
        exit(1);
    }
    return shader;
}

static GLuint program_of(const char *vs_text, const char *fs_text) {
    GLuint program = glCreateProgram();
    glAttachShader(program, shader_of(GL_VERTEX_SHADER, vs_text, 1));
    glAttachShader(program, shader_of(GL_FRAGMENT_SHADER, fs_text, 1));
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[2048];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    return program;
}

// Every pixel of the bound surface against `expected` (GL's rows, the bottom first).
static void check(const uint32_t *expected, int line) {
    uint32_t got[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    EXPECT(glGetError() == GL_NO_ERROR);
    for (int i = 0; i < W * H; i++)
        if (got[i] != expected[i]) {
            fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, i % W, i / W, got[i], expected[i]);
            exit(1);
        }
}

static void expect_string(GLenum name, const char *text) {
    const char *got = (const char *)glGetString(name);
    if (got == NULL || strcmp(got, text) != 0) { fprintf(stderr, "glGetString(0x%x): %s, expected %s\n", name, got ? got : "(null)", text); exit(1); }
}

static GLint integer(GLenum name) {
    GLint value = -1;
    glGetIntegerv(name, &value);
    EXPECT(glGetError() == GL_NO_ERROR);
    return value;
}

// GL_NUM_EXTENSIONS names, through glGetStringi, the extensions GL_EXTENSIONS lists (`list`, NULL in a core context).
static void expect_extensions(const char *list) {
    GLint count = integer(GL_NUM_EXTENSIONS);
    const char *at = list;
    for (GLint k = 0; k < count; k++) {
        const char *name = (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)k);
        EXPECT(name != NULL && list != NULL);
        size_t n = strlen(name);
        EXPECT(strncmp(at, name, n) == 0 && (at[n] == ' ' || at[n] == 0));
        at += n + (at[n] == ' ');
    }
    EXPECT(list == NULL || *at == 0);
    EXPECT(glGetStringi(GL_EXTENSIONS, (GLuint)count) == NULL && glGetError() == GL_INVALID_VALUE);
    EXPECT(glGetStringi(GL_VENDOR, 0) == NULL && glGetError() == GL_INVALID_ENUM);
}

// GLSL ES 3.00: a triangle covering the surface from gl_VertexID alone; a placed input read as its current value; per
// pixel, unsigned and signed integer arithmetic, shifts by signedness, a switch whose case falls into the next, a flat
// unsigned varying and texelFetch.
static const char *es3_vertex =
    "#version 300 es\n"
    "layout(location = 3) in float bias;\n"
    "flat out uint v_seed;\n"
    "void main() {\n"
    "    v_seed = 7u + uint(bias * 2.0);\n"
    "    gl_Position = vec4(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0, 0.0, 1.0);\n"
    "}\n";
static const char *es3_fragment =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "flat in uint v_seed;\n"
    "uniform highp sampler2D tex;\n"
    "layout(location = 0) out vec4 color;\n"
    "void main() {\n"
    "    uvec2 p = uvec2(gl_FragCoord.xy);\n"
    "    uint h = (p.x * 3u + p.y * 5u + v_seed) ^ (p.y << 2);\n"
    "    uint r = 0u;\n"
    "    switch (int(h % 4u)) {\n"
    "        case 0: r = 40u; break;\n"
    "        case 1: r = 80u;\n"
    "        case 2: r += 40u; break;\n"
    "        default: r = 200u;\n"
    "    }\n"
    "    int s = (-int(h & 255u)) >> 2;\n"
    "    uint b = uint(s & 255) ^ (0xF0000000u >> 28);\n"
    "    vec4 t = texelFetch(tex, ivec2(p % 2u), 0);\n"
    "    color = vec4(float(r) / 255.0, t.g, float(b) / 255.0, 1.0);\n"
    "}\n";

// The texture texelFetch reads: 2 by 2, its green channel distinct a texel.
static const uint8_t texels[16] = {0, 10, 0, 255, 0, 70, 0, 255, 0, 130, 0, 255, 0, 190, 0, 255};

static void es3_expected(uint32_t *expected, uint32_t seed) {
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) {
            uint32_t h = (x * 3u + y * 5u + seed) ^ (y << 2);
            uint32_t r = 0;
            switch (h % 4u) {
                case 0: r = 40; break;
                case 1: r = 80; r += 40; break;
                case 2: r += 40; break;
                default: r = 200;
            }
            int32_t s = (-(int32_t)(h & 255u)) >> 2;
            uint32_t b = (uint32_t)(s & 255) ^ (0xF0000000u >> 28);
            uint32_t g = texels[4 * ((y % 2) * 2 + (x % 2)) + 1];
            expected[y * W + x] = r | (g << 8) | (b << 16) | (255u << 24);
        }
}

// GLSL 3.30 core: a placed input from a buffer, implicit conversions, integer arithmetic, a lone output (location 0).
static const char *core_vertex =
    "#version 330 core\n"
    "layout(location = 2) in vec2 position;\n"
    "out vec2 v_cell;\n"
    "void main() {\n"
    "    v_cell = (position + 1) * 4;\n"
    "    gl_Position = vec4(position, 0, 1);\n"
    "}\n";
static const char *core_fragment =
    "#version 330 core\n"
    "in vec2 v_cell;\n"
    "out vec4 result;\n"
    "void main() {\n"
    "    ivec2 c = ivec2(gl_FragCoord.xy);\n"
    "    uint m = uint(c.x * 9 + c.y * 31) % 7u;\n"
    "    float f = float(m * 32u);\n"
    "    result = vec4(f / 255.0, (c.x << 4) / 255.0, (c.y | 64) / 255.0, 1);\n"
    "}\n";

// GLSL 1.50: one color over the surface.
static const char *legacy_vertex =
    "#version 150\n"
    "in vec2 position;\n"
    "void main() { gl_Position = vec4(position, 0.0, 1.0); }\n";
static const char *legacy_fragment =
    "#version 150\n"
    "out vec4 color;\n"
    "void main() { color = vec4(0.2, 0.4, 0.6, 1.0); }\n";

static const char *es2_vertex = "attribute vec4 p; void main() { gl_Position = p; }\n";

static void gated(void) {
    EXPECT(strcmp(eglQueryString(display, EGL_CLIENT_APIS), "OpenGL_ES") == 0);
    EXPECT(strstr(eglQueryString(display, EGL_EXTENSIONS), "EGL_KHR_create_context") == NULL);
    EXPECT(!eglBindAPI(EGL_OPENGL_API) && eglGetError() == EGL_BAD_PARAMETER);
    // ES 3.0's commands are not found (dEQP-EGL's get_proc_address cases expect none of an unoffered version).
    EXPECT(eglGetProcAddress("glGetStringi") == NULL);
    EGLint renderable = 0;
    EXPECT(eglGetConfigAttrib(display, config, EGL_RENDERABLE_TYPE, &renderable) && renderable == EGL_OPENGL_ES2_BIT);
    const EGLint es3[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    create(es3, EGL_NO_CONTEXT, EGL_BAD_CONFIG);
    const EGLint minor[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_CONTEXT_MINOR_VERSION_KHR, 0, EGL_NONE};
    create(minor, EGL_NO_CONTEXT, EGL_BAD_ATTRIBUTE);
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = create(es2, EGL_NO_CONTEXT, EGL_SUCCESS);
    EXPECT(eglDestroyContext(display, context));
}

int main(void) {
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const char *unfinished = getenv("TEZHIP_GL_UNFINISHED");
    const char *target = getenv("TEZHIP_GL_TARGET");
    int offered = target == NULL || strcmp(target, "metal") == 0 || (unfinished != NULL && strcmp(unfinished, "1") == 0);
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                             EGL_RENDERABLE_TYPE, offered ? EGL_OPENGL_ES3_BIT_KHR | EGL_OPENGL_BIT : EGL_OPENGL_ES2_BIT, EGL_NONE};
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);
    if (!offered) {
        gated();
        EXPECT(eglTerminate(display));
        puts("gl_versions (gated): ok");
        return 0;
    }

    // EGL: OpenGL bindable, EGL_KHR_create_context offered, configs rendering both APIs.
    EXPECT(strcmp(eglQueryString(display, EGL_CLIENT_APIS), "OpenGL OpenGL_ES") == 0);
    EXPECT(strstr(eglQueryString(display, EGL_EXTENSIONS), "EGL_KHR_create_context") != NULL);
    EXPECT(eglGetProcAddress("glGetStringi") != NULL);
    EGLint renderable = 0;
    EXPECT(eglGetConfigAttrib(display, config, EGL_RENDERABLE_TYPE, &renderable));
    EXPECT(renderable == (EGL_OPENGL_ES2_BIT | EGL_OPENGL_ES3_BIT_KHR | EGL_OPENGL_BIT));

    // ES contexts: 3.0, 3.1 and, on Metal, 3.2, not 3.3 or 2.1; neither desktop's flags nor its profile, nor robust access.
    const EGLint es3[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 0, EGL_NONE};
    EGLContext es = create(es3, EGL_NO_CONTEXT, EGL_SUCCESS);
    const EGLint es31[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    EXPECT(eglDestroyContext(display, create(es31, EGL_NO_CONTEXT, EGL_SUCCESS)));
    const EGLint es32[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 2, EGL_NONE};
    // (Apple GPUs' ES 3.2, whose commands are found; host Vulkan's needs TEZHIP_GL_UNFINISHED=2.)
    const int metal = target == NULL || strcmp(target, "metal") == 0;
    EGLContext newest = create(es32, EGL_NO_CONTEXT, metal ? EGL_SUCCESS : EGL_BAD_MATCH);
    if (metal) {
        EXPECT(eglMakeCurrent(display, surface, surface, newest));
        expect_string(GL_VERSION, "OpenGL ES 3.2 Tezhip");
        expect_string(GL_SHADING_LANGUAGE_VERSION, "OpenGL ES GLSL ES 3.20 Tezhip");
        EXPECT(integer(GL_MAJOR_VERSION) == 3 && integer(GL_MINOR_VERSION) == 2);
        expect_extensions((const char *)glGetString(GL_EXTENSIONS));
        EXPECT(strstr((const char *)glGetString(GL_EXTENSIONS), "GL_ANDROID_extension_pack_es31a") != NULL);
        EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) && eglDestroyContext(display, newest));
    }
    EXPECT(eglGetProcAddress("glPatchParameteri") != NULL && eglGetProcAddress("glBlendBarrier") != NULL);
    const EGLint es33[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    create(es33, EGL_NO_CONTEXT, EGL_BAD_MATCH);
    const EGLint es21[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    create(es21, EGL_NO_CONTEXT, EGL_BAD_MATCH);
    const EGLint es_forward[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_FLAGS_KHR, EGL_CONTEXT_OPENGL_FORWARD_COMPATIBLE_BIT_KHR, EGL_NONE};
    create(es_forward, EGL_NO_CONTEXT, EGL_BAD_ATTRIBUTE);
    const EGLint es_profile[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR, EGL_NONE};
    create(es_profile, EGL_NO_CONTEXT, EGL_BAD_ATTRIBUTE);
    const EGLint es_robust[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_FLAGS_KHR, EGL_CONTEXT_OPENGL_ROBUST_ACCESS_BIT_KHR, EGL_NONE};
    create(es_robust, EGL_NO_CONTEXT, EGL_BAD_MATCH);
    const EGLint es_reset[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_KHR, EGL_NO_RESET_NOTIFICATION_KHR, EGL_NONE};
    create(es_reset, EGL_NO_CONTEXT, EGL_BAD_ATTRIBUTE);
    const EGLint es_debug[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_FLAGS_KHR, EGL_CONTEXT_OPENGL_DEBUG_BIT_KHR, EGL_NONE};
    EXPECT(eglDestroyContext(display, create(es_debug, EGL_NO_CONTEXT, EGL_SUCCESS)));
    EGLint value = 0;
    EXPECT(eglQueryContext(display, es, EGL_CONTEXT_CLIENT_VERSION, &value) && value == 3);
    EXPECT(eglQueryContext(display, es, EGL_CONTEXT_CLIENT_TYPE, &value) && value == EGL_OPENGL_ES_API);

    // The ES 3.0 context: its strings and queries; a GLSL ES 3.00 program drawn; desktop GLSL refused.
    EXPECT(eglMakeCurrent(display, surface, surface, es));
    expect_string(GL_VERSION, "OpenGL ES 3.0 Tezhip");
    expect_string(GL_SHADING_LANGUAGE_VERSION, "OpenGL ES GLSL ES 3.00 Tezhip");
    EXPECT(integer(GL_MAJOR_VERSION) == 3 && integer(GL_MINOR_VERSION) == 0);
    expect_extensions((const char *)glGetString(GL_EXTENSIONS));
    GLint unused = 0;
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &unused);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    GLuint program = program_of(es3_vertex, es3_fragment);
    EXPECT(glGetAttribLocation(program, "bias") == 3);
    glUseProgram(program);
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glVertexAttrib1f(3, 1.5f);
    glViewport(0, 0, W, H);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    uint32_t expected[W * H];
    es3_expected(expected, 7 + 3);
    check(expected, __LINE__);
    shader_of(GL_VERTEX_SHADER, core_vertex, 0);
    shader_of(GL_VERTEX_SHADER, es2_vertex, 1);

    // An ES 2.0 context lacks ES 3.0: its version queries, glGetStringi and GLSL ES 3.00.
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext old = create(es2, es, EGL_SUCCESS);
    EXPECT(eglMakeCurrent(display, surface, surface, old));
    expect_string(GL_VERSION, "OpenGL ES 2.0 Tezhip");
    glGetIntegerv(GL_MAJOR_VERSION, &unused);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    EXPECT(glGetStringi(GL_EXTENSIONS, 0) == NULL && glGetError() == GL_INVALID_OPERATION);
    shader_of(GL_VERTEX_SHADER, es3_vertex, 0);

    // Desktop contexts: 3.3 core, and 3.2 core and 3.1 forward-compatible as 3.3 core; not the compatibility profile,
    // earlier versions, 3.1 without the forward-compatible flag, or sharing with an ES context.
    EXPECT(eglBindAPI(EGL_OPENGL_API) && eglQueryAPI() == EGL_OPENGL_API);
    const EGLint core33[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3,
                             EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR, EGL_NONE};
    EGLContext desktop = create(core33, EGL_NO_CONTEXT, EGL_SUCCESS);
    const EGLint reset33[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3,
                              EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_KHR, EGL_NO_RESET_NOTIFICATION_KHR, EGL_NONE};
    EXPECT(eglDestroyContext(display, create(reset33, EGL_NO_CONTEXT, EGL_SUCCESS)));
    // Without a version, OpenGL 1.0's: a compatibility context.
    const EGLint unversioned[] = {EGL_NONE};
    old_state(unversioned);
    const EGLint core32[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 2, EGL_NONE};
    EXPECT(eglDestroyContext(display, create(core32, desktop, EGL_SUCCESS)));
    const EGLint forward31[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1,
                                EGL_CONTEXT_FLAGS_KHR, EGL_CONTEXT_OPENGL_FORWARD_COMPATIBLE_BIT_KHR, EGL_NONE};
    EGLContext forward = create(forward31, EGL_NO_CONTEXT, EGL_SUCCESS);
    const EGLint plain31[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    old_state(plain31);
    const EGLint compatibility[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3,
                                    EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT_KHR, EGL_NONE};
    old_state(compatibility);
    const EGLint gl21[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 2, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    old_state(gl21);
    const EGLint gl41[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 4, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    EGLContext fourth = create(gl41, desktop, EGL_SUCCESS);
    const EGLint gl47[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 4, EGL_CONTEXT_MINOR_VERSION_KHR, 7, EGL_NONE};
    create(gl47, EGL_NO_CONTEXT, EGL_BAD_MATCH);
    const EGLint gl34[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 4, EGL_NONE};
    create(gl34, EGL_NO_CONTEXT, EGL_BAD_MATCH);
    old_state(NULL);
    create(core33, es, EGL_BAD_MATCH);
    EXPECT(eglQueryContext(display, desktop, EGL_CONTEXT_CLIENT_TYPE, &value) && value == EGL_OPENGL_API);

    // The 3.3 core context: its strings and queries, no GL_EXTENSIONS string; GLSL 3.30 and 1.50 programs drawn; GLSL ES
    // refused.
    EXPECT(eglMakeCurrent(display, surface, surface, desktop));
    expect_string(GL_VERSION, "3.3 (Core Profile) Tezhip");
    expect_string(GL_SHADING_LANGUAGE_VERSION, "3.30 Tezhip");
    EXPECT(integer(GL_MAJOR_VERSION) == 3 && integer(GL_MINOR_VERSION) == 3);
    EXPECT(integer(GL_CONTEXT_PROFILE_MASK) == GL_CONTEXT_CORE_PROFILE_BIT && integer(GL_CONTEXT_FLAGS) == 0);
    // Core lists the texture storage extensions, GL_KHR_robustness, GL_KHR_debug, GL_ARB_uniform_buffer_object
    // and GL_EXT_texture_filter_anisotropic, and the 31 offered under their own names (entries.txt's `offer core`).
    EXPECT(integer(GL_NUM_EXTENSIONS) == 37);
    EXPECT(integer(GL_NUM_PROGRAM_BINARY_FORMATS) == 0);
    // The old state's commands are found, and are this context's errors.
    void (*begin)(GLenum) = (void (*)(GLenum))eglGetProcAddress("glBegin");
    void (*matrix_mode)(GLenum) = (void (*)(GLenum))eglGetProcAddress("glMatrixMode");
    EXPECT(begin != NULL && matrix_mode != NULL);
    begin(GL_TRIANGLES);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    matrix_mode(0x1701);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    EXPECT(glGetString(GL_EXTENSIONS) == NULL && glGetError() == GL_INVALID_ENUM);
    expect_extensions(
        "GL_ARB_blend_func_extended GL_ARB_copy_buffer GL_ARB_debug_output GL_ARB_depth_buffer_float GL_ARB_depth_clamp"
        " GL_ARB_draw_elements_base_vertex GL_ARB_explicit_attrib_location GL_ARB_fragment_coord_conventions"
        " GL_ARB_framebuffer_object GL_ARB_framebuffer_sRGB GL_ARB_get_program_binary GL_ARB_half_float_vertex"
        " GL_ARB_instanced_arrays GL_ARB_map_buffer_range GL_ARB_occlusion_query2 GL_ARB_provoking_vertex GL_ARB_sampler_objects"
        " GL_ARB_seamless_cube_map GL_ARB_sync GL_ARB_texture_compression_rgtc GL_ARB_texture_multisample GL_ARB_texture_rg"
        " GL_ARB_texture_rgb10_a2ui GL_ARB_texture_swizzle GL_ARB_timer_query GL_ARB_vertex_array_bgra GL_ARB_vertex_array_object"
        " GL_ARB_vertex_type_2_10_10_10_rev GL_EXT_abgr GL_EXT_texture_compression_s3tc GL_EXT_texture_sRGB"
        " GL_ARB_texture_storage GL_ARB_texture_storage_multisample GL_KHR_robustness GL_KHR_debug GL_ARB_uniform_buffer_object GL_EXT_texture_filter_anisotropic");
    // Desktop core has no default vertex array object: without one bound, arrays are not set and nothing draws.
    program = program_of(core_vertex, core_fragment);
    EXPECT(glGetAttribLocation(program, "position") == 2);
    glUseProgram(program);
    const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    // Enabling an array is taken (the hidden default's, which nothing draws; as Mesa does).
    glEnableVertexAttribArray(2);
    EXPECT(glGetError() == GL_NO_ERROR);
    glViewport(0, 0, W, H);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    EXPECT(glGetError() == GL_INVALID_OPERATION);
    GLuint vertex_array = 0;
    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(2);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) {
            uint32_t m = (x * 9 + y * 31) % 7u;
            expected[y * W + x] = (m * 32) | ((x << 4) << 8) | ((y | 64) << 16) | (255u << 24);
        }
    check(expected, __LINE__);
    GLuint legacy = program_of(legacy_vertex, legacy_fragment);
    glBindAttribLocation(legacy, 2, "position");
    glLinkProgram(legacy);
    glUseProgram(legacy);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    // 0.2, 0.4 and 0.6 of 255, rounded.
    for (int i = 0; i < W * H; i++) expected[i] = 51u | (102u << 8) | (153u << 16) | (255u << 24);
    check(expected, __LINE__);
    shader_of(GL_VERTEX_SHADER, es3_vertex, 0);
    shader_of(GL_VERTEX_SHADER, es2_vertex, 0);

    // The 3.1 forward-compatible context is 3.3 core, reporting its flag.
    EXPECT(eglMakeCurrent(display, surface, surface, forward));
    EXPECT(integer(GL_MAJOR_VERSION) == 3 && integer(GL_MINOR_VERSION) == 3);
    EXPECT(integer(GL_CONTEXT_FLAGS) == GL_CONTEXT_FLAG_FORWARD_COMPATIBLE_BIT);

    // A 4.x context is 4.6's, whichever was asked for, its commands found.
    EXPECT(eglMakeCurrent(display, surface, surface, fourth));
    EXPECT(integer(GL_MAJOR_VERSION) == 4 && integer(GL_MINOR_VERSION) == 6);
    expect_string(GL_VERSION, "4.6 (Core Profile) Tezhip");
    expect_string(GL_SHADING_LANGUAGE_VERSION, "4.60 Tezhip");
    EXPECT(eglGetProcAddress("glSpecializeShader") && eglGetProcAddress("glCreateTextures"));

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_versions: ok");
    return 0;
}
