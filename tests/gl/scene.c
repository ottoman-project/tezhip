// Tezhip's OpenGL ES 2.0 scene client: the shared tile scenes (tests/scene/tile.h) drawn through
// libtezhip_gl into a 32x32 RGBA8 texture of a framebuffer object, with GLSL ES 1.00 versions of the tile shaders.
// Batched draws two textured halves; grid draws 256 cells, each with glBindTexture, glScissor and glDrawElements
// from buffers; tint draws the grid with each cell's tint in a uniform (glUniform4fv); materials alternates two
// programs, odd draws tinted (glUseProgram a draw). GL's own scenes draw the grid's image other ways: up draws each
// cell from client memory (glVertexAttribPointer to the quad, then glDrawArrays as a triangle fan), and sprites
// writes each cell's quad into a vertex buffer orphaned once a frame (glBufferData with no data), by glBufferSubData,
// and draws it as a strip. present draws the grid into a 32x32 window surface and swaps, the swap timed as the
// submission. A frame's recording ends after its last draw; glFlush submits it (present: eglSwapBuffers), and
// glFinish, untimed, waits for it. Timed runs (a draw count given) print tests/scene/timing.h's records; the last
// frame's pixels are read back (glReadPixels, rows flipped to the image's top-down order) and checked.
//
// Built with TEZHIP_SCENE_APPLE_GL, the same scenes run on Apple's OpenGL (a legacy-profile CGL context, the one
// whose API takes ES 2.0's calls as they are, client arrays among them; framebuffer objects through
// GL_EXT_framebuffer_object), as benchmark.py's applegl comparison route. present is Tezhip's alone.
//
//   gl_scene [DRAWS]
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef TEZHIP_SCENE_APPLE_GL
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#define glGenFramebuffers glGenFramebuffersEXT
#define glBindFramebuffer glBindFramebufferEXT
#define glFramebufferTexture2D glFramebufferTexture2DEXT
#define glCheckFramebufferStatus glCheckFramebufferStatusEXT
#define glDeleteFramebuffers glDeleteFramebuffersEXT
static const char route[] = "applegl";
#else
#include <EGL/egl.h>
#include <GLES2/gl2.h>
static const char route[] = "gl";
void *layer_metal(double width, double height);
void layer_release(void *layer);
#endif
#include "../scene/tile.h"
#include "../scene/timing.h"

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

// The quad's texture coordinates as the other clients have them: 0 at the left and the top (GL's y is up).
static const char *vertex_source =
    "attribute vec2 position;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "    gl_Position = vec4(position, 0.0, 1.0);\n"
    "    uv = vec2(position.x * 0.5 + 0.5, 0.5 - position.y * 0.5);\n"
    "}\n";
static const char *tile_source =
    "#ifdef GL_ES\n"
    "precision mediump float;\n"
    "#endif\n"
    "uniform sampler2D tile;\n"
    "varying vec2 uv;\n"
    "void main() { gl_FragColor = texture2D(tile, uv); }\n";
static const char *tint_source =
    "#ifdef GL_ES\n"
    "precision mediump float;\n"
    "#endif\n"
    "uniform sampler2D tile;\n"
    "uniform vec4 tint;\n"
    "varying vec2 uv;\n"
    "void main() { gl_FragColor = texture2D(tile, uv) * tint; }\n";

static GLuint program_of(const char *fragment_source) {
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &vertex_source, NULL);
    glShaderSource(fs, 1, &fragment_source, NULL);
    glCompileShader(vs);
    glCompileShader(fs);
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "position");
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[2048];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        return 0;
    }
    return program;
}

int main(int argc, char **argv) {
    EXPECT(argc == 1 || argc == 2);
    const int timing = argc == 2;
    const unsigned draws = timing ? (unsigned)strtoul(argv[1], NULL, 10) : 256;
    EXPECT(draws >= 1 && draws <= 65536);
    const enum SceneMode mode = scene_mode();
    EXPECT(mode == Batched || mode == Grid || mode == Tinted || mode == Materials || mode == UserPointer || mode == Sprites ||
        mode == Presented);
    if (mode != Batched) EXPECT(draws == 256);
    const int presented = mode == Presented;

#ifdef TEZHIP_SCENE_APPLE_GL
    EXPECT(!presented);
    const CGLPixelFormatAttribute attributes[] = {kCGLPFAAccelerated, kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_Legacy,
        (CGLPixelFormatAttribute)0};
    CGLPixelFormatObj format = NULL;
    GLint formats = 0;
    EXPECT(CGLChoosePixelFormat(attributes, &format, &formats) == kCGLNoError && format != NULL);
    CGLContextObj context = NULL;
    EXPECT(CGLCreateContext(format, NULL, &context) == kCGLNoError);
    CGLDestroyPixelFormat(format);
    EXPECT(CGLSetCurrentContext(context) == kCGLNoError);
#else
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, presented ? EGL_WINDOW_BIT : EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    void *layer = NULL;
    EGLSurface surface;
    if (presented) {
        layer = layer_metal(width, height);
        surface = eglCreateWindowSurface(display, config, (EGLNativeWindowType)layer, NULL);
    } else {
        const EGLint size[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
        surface = eglCreatePbufferSurface(display, config, size);
    }
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    // present swaps without waiting for vertical sync where the target offers it (as D3D9's present scene).
    if (presented) EXPECT(eglSwapInterval(display, 0));
#endif

    GLuint tile_program = program_of(tile_source), tint_program = program_of(tint_source);
    EXPECT(tile_program != 0 && tint_program != 0);
    const GLint tint_location = glGetUniformLocation(tint_program, "tint");
    EXPECT(tint_location >= 0);
    const GLuint program = scene_tinted(mode) ? tint_program : tile_program;

    // The quad (tile.h's corners) and its two triangles; sprites' buffer, a strip's quad a draw.
    GLuint buffers[3];
    glGenBuffers(3, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices, GL_STATIC_DRAW);
    const float strip[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    GLuint appended = buffers[2];

    // The two 2x2 tile textures (tile.h's RGBA texels; GL's first row is the image's top, at v = 0).
    GLuint textures[2];
    glGenTextures(2, textures);
    for (int t = 0; t < 2; t++) {
        glBindTexture(GL_TEXTURE_2D, textures[t]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, tiles[t]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    // The target: a 32x32 texture of a framebuffer object, or present's window.
    GLuint target = 0, framebuffer = 0;
    if (!presented) {
        glGenTextures(1, &target);
        glBindTexture(GL_TEXTURE_2D, target);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
        EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    }
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClearColor(0, 0, 0, 1);
    float tints[256][4];
    for (unsigned i = 0; i < 256; i++) {
        Material material;
        scene_tint(i, &material);
        memcpy(tints[i], material.rgba, sizeof tints[i]);
    }
    EXPECT(glGetError() == GL_NO_ERROR);

    // Timed runs draw 12 frames, or TEZHIP_SCENE_FRAMES's count (for profiling).
    static uint8_t pixels[width * height * 4];
    const char *frames_wanted = getenv("TEZHIP_SCENE_FRAMES");
    const unsigned frames = timing ? (frames_wanted && atoi(frames_wanted) > 0 ? (unsigned)atoi(frames_wanted) : 12) : 1;
    for (unsigned frame = 0; frame < frames; ++frame) {
        uint64_t begin = sample_ticks();
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glViewport(0, 0, width, height);
        glUseProgram(program);
        glBindBuffer(GL_ARRAY_BUFFER, mode == Sprites ? appended : buffers[0]);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
        if (mode == Sprites) glBufferData(GL_ARRAY_BUFFER, 256 * sizeof strip, NULL, GL_STREAM_DRAW);
        if (mode != UserPointer) glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
        glEnableVertexAttribArray(0);
        glDisable(GL_SCISSOR_TEST);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        for (unsigned i = 0; i < batch_count(mode, draws); ++i) {
            SceneBatch batch = scene_batch(mode, draws, i);
            glBindTexture(GL_TEXTURE_2D, textures[batch.texture]);
            if (mode == Materials) glUseProgram(i % 2 ? tint_program : tile_program);
            if (scene_tinted(mode) || (mode == Materials && i % 2)) glUniform4fv(tint_location, 1, tints[i]);
            glScissor((GLint)batch.x, (GLint)(height - batch.y - batch.h), (GLsizei)batch.w, (GLsizei)batch.h);
            if (mode == UserPointer) {
                glBindBuffer(GL_ARRAY_BUFFER, 0);
                glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, vertices);
                glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
                continue;
            }
            if (mode == Sprites) {
                glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(i * sizeof strip), sizeof strip, strip);
                glDrawArrays(GL_TRIANGLE_STRIP, (GLint)(i * 4), 4);
                continue;
            }
            for (unsigned long draw = 0; draw < batch.repeats; ++draw) glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL);
        }
        uint64_t recorded = sample_ticks();
        // The last frame's pixels, before present's swap leaves its back buffer undefined.
        if (frame == frames - 1) glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
#ifdef TEZHIP_SCENE_APPLE_GL
        glFlush();
#else
        if (presented) EXPECT(eglSwapBuffers(display, surface));
        else glFlush();
#endif
        uint64_t submitted = sample_ticks();
        glFinish();
        if (timing) frame_sample(route, draws, frame, begin, recorded, submitted);
    }
    EXPECT(glGetError() == GL_NO_ERROR);

    // GL's rows from the bottom, as tile.h's from the top.
    static uint8_t image[width * height * 4];
    for (unsigned y = 0; y < height; y++) memcpy(image + y * width * 4, pixels + (height - 1 - y) * width * 4, width * 4);
    EXPECT(check_pixels(image, width * 4, draws, mode) == 0);

    if (framebuffer) glDeleteFramebuffers(1, &framebuffer);
    if (target) glDeleteTextures(1, &target);
    glDeleteTextures(2, textures);
    glDeleteBuffers(3, buffers);
    glDeleteProgram(tile_program);
    glDeleteProgram(tint_program);
#ifdef TEZHIP_SCENE_APPLE_GL
    CGLSetCurrentContext(NULL);
    CGLDestroyContext(context);
#else
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, context) && eglDestroySurface(display, surface) && eglTerminate(display));
    if (layer) layer_release(layer);
#endif
    if (!timing) printf("%s scene: ok\n", route);
    return 0;
}
