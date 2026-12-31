// Tezhip's sampling features of ES 3.2 in an ES 3.1 context, each sample of an integer
// multisample texture (values in 256ths) read back by texelFetch in a compute shader: GL_OES_sample_variables' built-ins (gl_SampleID, gl_SamplePosition
// against glGetMultisamplefv's, gl_SampleMaskIn, gl_SampleMask, gl_NumSamples); GL_OES_shader_multisample_interpolation's
// `sample` inputs and interpolateAt* of inputs, array elements (constant and dynamic), and in functions, against a varying
// that is the window position; GL_OES_sample_shading's glMinSampleShading; and the errors, state and extension rules.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define NEAR(got, wanted) WITHIN(got, wanted, 0.02)
#define WITHIN(got, wanted, most) do { double g_ = (got), w_ = (wanted); if (!(fabs(g_ - w_) < (most))) { fprintf(stderr, "%s:%d: %s is %f, expected %f (pixel %d %d sample %d)\n", __FILE__, __LINE__, #got, g_, w_, x, y, s); exit(1); } } while (0)
#define W 8
#define H 4
#define S 4

#define COMMANDS(X) \
    X(PFNGLTEXSTORAGE2DMULTISAMPLEPROC, glTexStorage2DMultisample) X(PFNGLGETMULTISAMPLEFVPROC, glGetMultisamplefv) \
    X(PFNGLDISPATCHCOMPUTEPROC, glDispatchCompute) X(PFNGLMEMORYBARRIERPROC, glMemoryBarrier) X(PFNGLMINSAMPLESHADINGOESPROC, glMinSampleShadingOES)
#define DECLARE(type, name) static type p_##name;
COMMANDS(DECLARE)

static GLuint compiled(GLenum kind, const char *text, GLint *status, char *log) {
    GLuint shader = glCreateShader(kind);
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, status);
    glGetShaderInfoLog(shader, 4096, NULL, log);
    return shader;
}

static GLuint program_of(const char *vertex, const char *fragment, const char *compute) {
    GLuint program = glCreateProgram();
    const char *texts[3] = {vertex, fragment, compute};
    const GLenum kinds[3] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER, GL_COMPUTE_SHADER};
    for (int k = 0; k < 3; k++) {
        if (!texts[k]) continue;
        GLint status; char log[4096];
        GLuint shader = compiled(kinds[k], texts[k], &status, log);
        if (!status) { fprintf(stderr, "compile failed:\n%s\n%s\n", log, texts[k]); exit(1); }
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint status = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    if (!status) { char log[4096]; glGetProgramInfoLog(program, sizeof log, NULL, log); fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    NO_ERROR();
    return program;
}

// A triangle over the target; `at` its window position in pixels, `many` arrays of it moved by 10 an element.
static const char *vertex_text = "#version 310 es\nout vec2 at; out vec2 many[3]; out float one[2]; flat out int whole;\n"
    "void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0; gl_Position = vec4(p, 0, 1);\n"
    "at = (p + 1.0) * 0.5 * vec2(8, 4); for (int k = 0; k < 3; k++) many[k] = at + float(k) * 10.0; one[0] = at.x; one[1] = at.y + 50.0; whole = 7; }\n";

static GLuint image, framebuffer, results, reader;
static float samples[H][W][S][4];
static float positions[S][2];

static void read_samples(void) {
    p_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, image);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
    glUseProgram(reader);
    p_glDispatchCompute(W, H, 1);
    p_glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    const void *mapped = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof samples, GL_MAP_READ_BIT);
    EXPECT(mapped != NULL);
    memcpy(samples, mapped, sizeof samples);
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    NO_ERROR();
}

static void draw(const char *head, const char *body) {
    char text[4096];
    snprintf(text, sizeof text, "#version 310 es\n#extension GL_OES_sample_variables : require\n#extension GL_OES_shader_multisample_interpolation : require\n"
        "precision highp float; precision highp int;\n%s\nout ivec4 stored;\nvoid main() { vec4 color; %s stored = ivec4(floor(color * 256.0 + 0.5)); }\n", head, body);
    GLuint program = program_of(vertex_text, text, NULL);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, W, H);
    glClearBufferiv(GL_COLOR, 0, (const GLint[4]){-256, -256, -256, -256});
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    NO_ERROR();
    glDeleteProgram(program);
    read_samples();
}

#define EACH for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) for (int s = 0; s < S; s++)

static void variables(void) {
    draw("", "color = vec4(gl_SampleID, gl_SamplePosition, gl_NumSamples);");
    EACH {
        NEAR(samples[y][x][s][0], s); NEAR(samples[y][x][s][1], positions[s][0]); NEAR(samples[y][x][s][2], positions[s][1]); NEAR(samples[y][x][s][3], S);
    }
    // Run once a sample, the mask in is that sample's bit; once a pixel, every covered one's.
    draw("", "color = vec4(gl_SampleMaskIn[0], gl_SampleID, gl_MaxSamples, gl_SampleMaskIn.length());");
    EACH { NEAR(samples[y][x][s][0], 1 << s); NEAR(samples[y][x][s][2], 4); NEAR(samples[y][x][s][3], 1); }
    draw("", "color = vec4(gl_SampleMaskIn[0]);");
    // (Metal's rasterizer splits a pixel of the triangle into two fragments of 3 samples and 1: each sample's mask holds
    // it, and those of the samples it names are the same.)
    EACH {
        int mask = (int)samples[y][x][s][0];
        EXPECT(mask > 0 && mask < 16 && mask >> s & 1);
        for (int t = 0; t < S; t++) EXPECT(!(mask >> t & 1) || (int)samples[y][x][t][0] == mask);
    }
    // The mask out, each pixel its own, and read back in the shader; a sample's own.
    draw("", "gl_SampleMask[0] = int(gl_FragCoord.x); color = vec4(gl_SampleMask[0], gl_NumSamples, 0, 1);");
    EACH if (x >> s & 1) { NEAR(samples[y][x][s][0], x); NEAR(samples[y][x][s][1], S); } else NEAR(samples[y][x][s][0], -1);
    draw("", "gl_SampleMask[0] = (gl_SampleID & 1) == 1 ? -1 : 0; color = vec4(1);");
    EACH NEAR(samples[y][x][s][0], s & 1 ? 1 : -1);
    // With GL's own mask, on both sides.
    glEnable(GL_SAMPLE_COVERAGE);
    glSampleCoverage(0.5f, GL_FALSE);
    draw("", "gl_SampleMask[0] = 6; color = vec4(2);");
    int kept = 0;
    EACH { NEAR(samples[y][x][s][0], samples[0][0][s][0]); if (x + y == 0 && samples[0][0][s][0] > 0) { kept++; EXPECT(6 >> s & 1); } }
    EXPECT(kept >= 1 && kept <= 2);
    glDisable(GL_SAMPLE_COVERAGE);
}

static void interpolation(void) {
    // MoltenVK's offsets are a sixteenth of a pixel low: SPIRV-Cross adds 7/16 where Metal's start 8/16 from the center.
    const char *target = getenv("TEZHIP_GL_TARGET");
    double offset = target && !strcmp(target, "vulkan") ? 0.08 : 0.02;
    draw("sample in vec2 at;", "color = vec4(at, 0, 0);");
    EACH { NEAR(samples[y][x][s][0], x + positions[s][0]); NEAR(samples[y][x][s][1], y + positions[s][1]); }
    // The whole pixel's: its center, a sample of it, an offset; in a function, and beside the plain input.
    draw("in vec2 at; vec4 both(int k, vec2 o) { return vec4(interpolateAtSample(at, k), interpolateAtOffset(at, o)); }",
        "color = both(int(gl_FragCoord.x) & 3, vec2(0.25, -0.5));");
    EACH {
        NEAR(samples[y][x][s][0], x + positions[x & 3][0]); NEAR(samples[y][x][s][1], y + positions[x & 3][1]);
        WITHIN(samples[y][x][s][2], x + 0.75, offset); WITHIN(samples[y][x][s][3], y, offset);
    }
    draw("in vec2 at; flat in int whole;", "color = vec4(interpolateAtCentroid(at), at.x, whole);");
    // (In the pixel: the split pixel's fragments have centroids of their own.)
    EACH {
        EXPECT(fabs(samples[y][x][s][0] - x - 0.5) <= 0.5 && fabs(samples[y][x][s][1] - y - 0.5) <= 0.5);
        NEAR(samples[y][x][s][2], x + 0.5); NEAR(samples[y][x][s][3], 7);
    }
    // Array elements, by a constant and by an index, beside the array's plain reads.
    draw("in vec2 many[3]; in float one[2]; vec2 pick(int k) { return interpolateAtOffset(many[k], vec2(0.25)); }",
        "int k = int(gl_FragCoord.x) % 3; color = vec4(pick(k), interpolateAtSample(one[1], 2), many[k].x + one[0]);");
    EACH {
        WITHIN(samples[y][x][s][0], x + 0.75 + 10 * (x % 3), offset); WITHIN(samples[y][x][s][1], y + 0.75 + 10 * (x % 3), offset);
        NEAR(samples[y][x][s][2], y + positions[2][1] + 50); NEAR(samples[y][x][s][3], 2 * (x + 0.5) + 10 * (x % 3));
    }
}

static void shading(void) {
    GLfloat value = -1;
    glGetFloatv(GL_MIN_SAMPLE_SHADING_VALUE_OES, &value);
    EXPECT(value == 0 && !glIsEnabled(GL_SAMPLE_SHADING_OES));
    p_glMinSampleShadingOES(3);
    glGetFloatv(GL_MIN_SAMPLE_SHADING_VALUE_OES, &value);
    EXPECT(value == 1);
    // Off, a pixel's samples are one value; on, each its own.
    const char *plain = "color = vec4(at, 0, 0);";
    draw("in vec2 at;", plain);
    EACH NEAR(samples[y][x][s][0], x + 0.5);
    glEnable(GL_SAMPLE_SHADING_OES);
    EXPECT(glIsEnabled(GL_SAMPLE_SHADING_OES));
    draw("in vec2 at;", plain);
    EACH { NEAR(samples[y][x][s][0], x + positions[s][0]); NEAR(samples[y][x][s][1], y + positions[s][1]); }
    p_glMinSampleShadingOES(0.25f);    // one of four samples asked for
    draw("in vec2 at;", plain);
    EACH NEAR(samples[y][x][s][0], x + 0.5);
    glDisable(GL_SAMPLE_SHADING_OES);
    GLfloat low = 0, high = 0;
    GLint bits = 0;
    glGetFloatv(GL_MIN_FRAGMENT_INTERPOLATION_OFFSET_OES, &low);
    glGetFloatv(GL_MAX_FRAGMENT_INTERPOLATION_OFFSET_OES, &high);
    glGetIntegerv(GL_FRAGMENT_INTERPOLATION_OFFSET_BITS_OES, &bits);
    EXPECT(low <= -0.5f && bits >= 4 && high >= 0.5f - ldexpf(1, -bits));
    NO_ERROR();
}

// A single-sampled destination takes every fragment, whatever the mask.
static void single(void) {
    GLuint buffer, target;
    glGenRenderbuffers(1, &buffer);
    glBindRenderbuffer(GL_RENDERBUFFER, buffer);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
    glGenFramebuffers(1, &target);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, buffer);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint program = program_of(vertex_text, "#version 310 es\n#extension GL_OES_sample_variables : require\nprecision highp float; out vec4 c;\n"
        "void main() { gl_SampleMask[0] = 0; c = vec4(float(gl_NumSamples) / 255.0, gl_SampleID, gl_SampleMaskIn[0], 1); }", NULL);
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    uint8_t pixels[H][W][4];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        const uint8_t *p = pixels[y][x];
        if (p[0] != 1 || p[1] != 0 || p[2] != 255 || p[3] != 255) { fprintf(stderr, "single %d %d: %d %d %d %d\n", x, y, p[0], p[1], p[2], p[3]); exit(1); }
    }
    NO_ERROR();
    glDeleteProgram(program);
    glDeleteFramebuffers(1, &target);
    glDeleteRenderbuffers(1, &buffer);
}

// What a fragment shader's compile says.
static void refused(const char *text, const char *wanted) {
    GLint status; char log[4096];
    glDeleteShader(compiled(GL_FRAGMENT_SHADER, text, &status, log));
    if (status || !strstr(log, wanted)) { fprintf(stderr, "expected \"%s\" of\n%s\ngot %d: %s\n", wanted, text, status, log); exit(1); }
}

static void rules(void) {
#define VARIABLES "#version 310 es\n#extension GL_OES_sample_variables : enable\nprecision highp float; out vec4 c;\n"
#define INTERPOLATION "#version 310 es\n#extension GL_OES_shader_multisample_interpolation : enable\nprecision highp float; out vec4 c;\n"
    refused("#version 310 es\nprecision highp float; out vec4 c; void main() { c = vec4(gl_SampleID); }", "required extension not requested");
    refused("#version 310 es\nprecision highp float; out vec4 c; in vec4 v; void main() { c = interpolateAtCentroid(v); }", "required extension not requested");
    refused("#version 310 es\nprecision highp float; out vec4 c; sample in vec4 v; void main() { c = v; }", "eserved word");
    refused("#version 300 es\n#extension GL_OES_sample_variables : require\nvoid main() {}", "extension not supported");
    refused(VARIABLES "void main() { gl_SampleID = 1; c = vec4(0); }", "l-value");
    refused(VARIABLES "void main() { gl_SampleMask[1] = 1; c = vec4(0); }", "out of range");
    refused(INTERPOLATION "in vec4 v; void main() { c = vec4(interpolateAtCentroid(v.xy), 0, 0); }", "must be an interpolant");
    refused(INTERPOLATION "in vec4 v; void main() { vec4 w = v; c = interpolateAtCentroid(w); }", "must be an interpolant");
    refused(INTERPOLATION "in vec4 v; void main() { c = vec4(interpolateAtSample(v[1], 0)); }", "must be an interpolant");
    refused(INTERPOLATION "sample centroid in vec4 v; void main() { c = v; }", "auxiliary");
    refused(INTERPOLATION "struct S { vec4 a; }; in S v; void main() { c = interpolateAtCentroid(v.a); }", "must be an interpolant");
    // The macros name them.
    GLint status; char log[4096];
    glDeleteShader(compiled(GL_FRAGMENT_SHADER, "#version 310 es\n#if !defined(GL_OES_sample_variables) || !defined(GL_OES_shader_multisample_interpolation)\n#error\n#endif\nvoid main() {}", &status, log));
    EXPECT(status);
    const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
    EXPECT(strstr(extensions, "GL_OES_sample_variables") && strstr(extensions, "GL_OES_shader_multisample_interpolation") && strstr(extensions, "GL_OES_sample_shading"));
    NO_ERROR();
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
    EGLConfig config; EGLint count;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    const EGLint sizes[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, sizes);
    const EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
#define FIND(type, name) p_##name = (type)eglGetProcAddress(#name); EXPECT(p_##name != NULL);
    COMMANDS(FIND)
    GLuint arrays;
    glGenVertexArrays(1, &arrays);
    glBindVertexArray(arrays);
    glGenTextures(1, &image);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, image);
    p_glTexStorage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, S, GL_RGBA32I, W, H, GL_TRUE);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, image, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "framebuffer 0x%x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER)); exit(1); }
    for (int s = 0; s < S; s++) p_glGetMultisamplefv(GL_SAMPLE_POSITION, (GLuint)s, positions[s]);
    glGenBuffers(1, &results);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof samples, NULL, GL_STREAM_READ);
    reader = program_of(NULL, NULL, "#version 310 es\nlayout(local_size_x = 1) in; uniform highp isampler2DMS image;\n"
        "layout(std430, binding = 0) buffer Out { vec4 c[]; };\n"
        "void main() { ivec2 p = ivec2(gl_GlobalInvocationID.xy); for (int s = 0; s < 4; s++) c[(p.y * 8 + p.x) * 4 + s] = vec4(texelFetch(image, p, s)) / 256.0; }\n");
    NO_ERROR();
    variables();
    interpolation();
    shading();
    single();
    rules();
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(display);
    printf("sample variables, interpolation and shading OK\n");
    return 0;
}
