// How the stages of separable programs match in GL 4.6 core contexts (GL 4.5, 7.4.1). ES refuses a pipeline
// whose programs do not match exactly (tests/gl/pipelines.c); desktop GL draws it, with no error, and says what holds: an input
// with a location takes the output of its location whatever the names and whatever else does not match, and one narrower than
// its output takes that output's first components. The values GL leaves undefined are not checked, only that the draw is made.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define SIDE 8

static GLuint pipeline;

static GLuint program_of(GLenum stage, const char *declarations, const char *body, const char *name) {
    char text[4096];
    // The built-in block, redeclared as separable programs must.
    const char *block = stage == GL_VERTEX_SHADER ? "out gl_PerVertex { vec4 gl_Position; };\n" : stage == GL_FRAGMENT_SHADER ? "" :
        stage == GL_TESS_CONTROL_SHADER ? "in gl_PerVertex { vec4 gl_Position; } gl_in[];\nout gl_PerVertex { vec4 gl_Position; } gl_out[];\n" :
        "in gl_PerVertex { vec4 gl_Position; } gl_in[];\nout gl_PerVertex { vec4 gl_Position; };\n";
    snprintf(text, sizeof text, "%s\n%s%s\nvoid main() {\n%s\n}\n", strstr(declarations, "component") || strstr(body, "component") ? "#version 440 core" : "#version 410 core", block, declarations, body);
    const char *source = text;
    GLuint program = glCreateShaderProgramv(stage, 1, &source);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) { char log[2048]; glGetProgramInfoLog(program, sizeof log, NULL, log); fprintf(stderr, "%s: %s\n%s\n", name, log, text); exit(1); }
    return program;
}

static const struct { GLenum stage; GLbitfield bit; } stages[] = {{GL_VERTEX_SHADER, GL_VERTEX_SHADER_BIT}, {GL_TESS_CONTROL_SHADER, GL_TESS_CONTROL_SHADER_BIT},
    {GL_TESS_EVALUATION_SHADER, GL_TESS_EVALUATION_SHADER_BIT}, {GL_GEOMETRY_SHADER, GL_GEOMETRY_SHADER_BIT}, {GL_FRAGMENT_SHADER, GL_FRAGMENT_SHADER_BIT}};

static int failed = 0, metal;

// Draws with a program a stage given (declarations, body; NULL for a stage left out) and checks the color, unless `red` < 0.
static void draws(const char *name, const char *const text[5][2], int red, int green, int blue) {
    GLuint made[5] = {0};
    for (int k = 0; k < 5; k++) {
        if (text[k][0]) made[k] = program_of(stages[k].stage, text[k][0], text[k][1], name);
        // (Host Vulkan has no tessellation or geometry stages to name.)
        if (metal || k == 0 || k == 4) glUseProgramStages(pipeline, stages[k].bit, made[k]);
    }
    glClearColor(1, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (text[1][0]) glPatchParameteri(GL_PATCH_VERTICES, 3);
    glDrawArrays(text[1][0] ? GL_PATCHES : GL_TRIANGLES, 0, 3);
    GLenum error = glGetError();
    unsigned char got[SIDE * SIDE * 4];
    glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, got);
    const unsigned char *p = got + 4 * (SIDE * SIDE / 2 + SIDE / 2);
    // Undefined inputs still draw: the fragment stages of those cases write alpha 0 themselves.
    int good = error == GL_NO_ERROR && (red >= 0 ? abs(p[0] - red) <= 1 && abs(p[1] - green) <= 1 && abs(p[2] - blue) <= 1 && p[3] == 255 : p[3] == 0);
    if (!good) {
        fprintf(stderr, "%s: error 0x%x, pixel %d %d %d %d, expected %d %d %d\n", name, error, p[0], p[1], p[2], p[3], red, green, blue);
        failed = 1;
    }
    for (int k = 0; k < 5; k++) if (made[k]) glDeleteProgram(made[k]);
}

#define CORNER "gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0.0, 1.0);\n"
#define PAIR(name, out, write, in, read, r, g, b) \
    draws(name, (const char *const[5][2]){{out, CORNER write}, {0}, {0}, {0}, {in "\nlayout(location = 0) out vec4 color;", read}}, r, g, b)

static void vertex_and_fragment(void) {
    PAIR("exact, other names", "layout(location = 1) out vec4 a;", "a = vec4(0.2, 0.4, 0.6, 0.8);", "layout(location = 1) in vec4 b;", "color = vec4(b.xyz, 1);", 51, 102, 153);
    PAIR("vec2 of vec4", "layout(location = 1) out vec4 a;", "a = vec4(0.2, 0.4, 0.6, 0.8);", "layout(location = 1) in vec2 b;", "color = vec4(b, 0, 1);", 51, 102, 0);
    PAIR("float of vec3", "layout(location = 2) out vec3 a;", "a = vec3(0.2, 0.4, 0.6);", "layout(location = 2) in float b;", "color = vec4(b, 1, 0, 1);", 51, 255, 0);
    PAIR("int of ivec4", "layout(location = 0) flat out ivec4 a;", "a = ivec4(51, 7, 8, 9);", "layout(location = 0) flat in int b;", "color = vec4(float(b) / 255.0, 0, 1, 1);", 51, 0, 255);
    PAIR("uvec2 of uvec3", "layout(location = 0) flat out uvec3 a;", "a = uvec3(51, 102, 8);", "layout(location = 0) flat in uvec2 b;", "color = vec4(vec2(b) / 255.0, 1, 1);", 51, 102, 255);
    PAIR("vec2 of vec3 at a component", "layout(location = 1, component = 1) out vec3 a; layout(location = 1, component = 0) out float c;",
         "a = vec3(0.2, 0.4, 0.6); c = 0.8;", "layout(location = 1, component = 1) in vec2 b; layout(location = 1, component = 0) in float d;", "color = vec4(b, d, 1);", 51, 102, 204);
    // What else does not match leaves these as they are.
    PAIR("beside an input without an output", "layout(location = 1) out vec4 a;", "a = vec4(0.2, 0.4, 0.6, 1);",
         "layout(location = 1) in vec4 a; layout(location = 3) in vec4 missing;", "color = vec4(a.xyz, 1); if (missing.x > 1e30) color.a = 0.5;", 51, 102, 153);
    PAIR("beside an output without an input", "layout(location = 1) out vec4 a; layout(location = 2) out vec4 extra; out vec4 named;", "a = vec4(0.2, 0.4, 0.6, 1); extra = named = vec4(9);",
         "layout(location = 1) in vec4 a;", "color = vec4(a.xyz, 1);", 51, 102, 153);
    // Undefined values, but drawn, without an error.
    PAIR("vec4 of vec2", "layout(location = 1) out vec2 a;", "a = vec2(0.2, 0.4);", "layout(location = 1) in vec4 b;", "color = vec4(b.xyz, 0);", -1, 0, 0);
    PAIR("float of int", "layout(location = 1) flat out int a;", "a = 3;", "layout(location = 1) in float b;", "color = vec4(b, 0, 0, 0);", -1, 0, 0);
    PAIR("another interpolation", "layout(location = 1) noperspective out vec4 a;", "a = vec4(0.2);", "layout(location = 1) in vec4 b;", "color = vec4(b.xyz, 0);", -1, 0, 0);
    PAIR("flat on one side", "layout(location = 1) flat out vec4 a;", "a = vec4(0.2);", "layout(location = 1) in vec4 b;", "color = vec4(b.xyz, 0);", -1, 0, 0);
    PAIR("a name of two types", "out vec4 a;", "a = vec4(0.2);", "in vec2 a;", "color = vec4(a, 0, 0);", -1, 0, 0);
    PAIR("a name one side alone has", "out vec4 a;", "a = vec4(0.2);", "in vec4 b;", "color = vec4(b.xyz, 0);", -1, 0, 0);
    PAIR("arrays of two sizes", "layout(location = 1) out vec4 a[3];", "a[0] = a[1] = a[2] = vec4(0.2);", "layout(location = 1) in vec4 a[2];", "color = vec4(a[1].xyz, 0);", -1, 0, 0);
    PAIR("blocks with other members", "out Block { vec4 a; vec2 b; } o;", "o.a = vec4(0.2); o.b = vec2(1);", "in Block { vec4 a; } i;", "color = vec4(i.a.xyz, 0);", -1, 0, 0);
}

static void between(void) {
    char gs[512], tes[512];
    snprintf(gs, sizeof gs, "layout(triangles) in; layout(triangle_strip, max_vertices = 3) out;\nlayout(location = 1) in vec2 b[]; layout(location = 2) out vec4 c;");
    draws("geometry stage: vec2 of vec4, then float of vec4", (const char *const[5][2]){{"layout(location = 1) out vec4 a;", CORNER "a = vec4(0.2, 0.4, 0.6, 0.8);"}, {0}, {0},
        {gs, "for (int k = 0; k < 3; k++) { gl_Position = gl_in[k].gl_Position; c = vec4(b[k], 0.6, 1); EmitVertex(); }"},
        {"layout(location = 2) in vec2 d; layout(location = 0) out vec4 color;", "color = vec4(d, 0, 1);"}}, 51, 102, 0);
    snprintf(tes, sizeof tes, "layout(triangles) in;\nlayout(location = 2) in vec3 c[]; layout(location = 3) patch in float whole; layout(location = 1) out vec4 d;");
    draws("tessellation stages: narrower at each", (const char *const[5][2]){{"layout(location = 1) out vec4 a;", CORNER "a = vec4(0.2, 0.4, 0.6, 0.8);"},
        {"layout(vertices = 3) out;\nlayout(location = 1) in vec3 b[]; layout(location = 2) out vec4 c[]; layout(location = 3) patch out vec2 whole;",
         "gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position; c[gl_InvocationID] = vec4(b[gl_InvocationID], 1); whole = vec2(0.8, 0);\n"
         "gl_TessLevelOuter[0] = gl_TessLevelOuter[1] = gl_TessLevelOuter[2] = gl_TessLevelInner[0] = 1.0;"},
        {tes, "gl_Position = gl_TessCoord.x * gl_in[0].gl_Position + gl_TessCoord.y * gl_in[1].gl_Position + gl_TessCoord.z * gl_in[2].gl_Position; d = vec4(c[0].xy, whole, 1);"},
        {0}, {"layout(location = 1) in vec3 e; layout(location = 0) out vec4 color;", "color = vec4(e, 1);"}}, 51, 102, 204);
}

int main(void) {
    const char *target = getenv("TEZHIP_GL_TARGET");
    metal = !target || strcmp(target, "vulkan");
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    const EGLint size[] = {EGL_WIDTH, SIDE, EGL_HEIGHT, SIDE, EGL_NONE};
    const EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 6, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenProgramPipelines(1, &pipeline);
    glBindProgramPipeline(pipeline);
    vertex_and_fragment();
    if (metal) between();
    EXPECT(eglTerminate(display));
    if (failed) return 1;
    puts("separable programs match as desktop GL has it");
    return 0;
}
