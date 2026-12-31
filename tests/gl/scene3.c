// Tezhip's OpenGL 3.3 core scene client: GL 3's ways of drawing the shared tile scenes (tests/scene/tile.h)
// into a 32x32 RGBA8 texture of a framebuffer object, 256 draws a frame, each binding a texture:
//   ranges     the tint scene, each draw's tint a range of one prebuilt uniform buffer (glBindBufferRange)
//   mapped     the tint scene, each draw's tint written first through glMapBufferRange (unsynchronized, its range
//              invalidated) into a uniform buffer orphaned once a frame, then bound as ranges does
//   vaos       the grid, each cell drawn from a vertex array object of its own (glBindVertexArray a draw)
//   instanced the tint scene, each draw four instances (a cell's pixels), its per-instance rectangles and tints found by
//              moving two attribute pointers (glVertexAttribDivisor; GL 3.3 has no base instance)
//   threads    the grid, or a multiple of its 256 draws, in slices of TEZHIP_SCENE_THREADS contexts of one share group, each
//              on a thread of its own drawing into a texture of its own; each draw sets its vertex and index buffers, as
//              the D3D11 and D3D12 threads scenes do
// A frame's recording ends after its last draw (threads: the last thread's), glFlush submits it, and glFinish, untimed,
// waits. Timed runs (a draw count given) print tests/scene/timing.h's records; the last frame's pixels are checked.
//
// Built with TEZHIP_SCENE_APPLE_GL, the same source runs in a core-profile CGL context of Apple's OpenGL (benchmark.py's
// applegl route).
//
//   gl3_scene [DRAWS]
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef TEZHIP_SCENE_APPLE_GL
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
static const char route[] = "applegl";
typedef CGLContextObj Context;
static CGLPixelFormatObj format;
#else
#define EGL_EGLEXT_PROTOTYPES 1
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
static const char route[] = "gl";
typedef EGLContext Context;
static EGLDisplay display;
static EGLConfig config;
#endif
#include "../scene/tile.h"
#include "../scene/timing.h"

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

enum { cells = 256, stride = 256, thread_limit = 8 };

static Context make_context(Context share) {
#ifdef TEZHIP_SCENE_APPLE_GL
    Context context = NULL;
    EXPECT(CGLCreateContext(format, share, &context) == kCGLNoError);
#else
    const EGLint core33[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3,
                             EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR, EGL_NONE};
    Context context = eglCreateContext(display, config, share, core33);
    EXPECT(context != EGL_NO_CONTEXT);
#endif
    return context;
}

static void make_current(Context context) {
#ifdef TEZHIP_SCENE_APPLE_GL
    EXPECT(CGLSetCurrentContext(context) == kCGLNoError);
#else
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
#endif
}

static void destroy_context(Context context) {
#ifdef TEZHIP_SCENE_APPLE_GL
    EXPECT(CGLDestroyContext(context) == kCGLNoError);
#else
    EXPECT(eglDestroyContext(display, context));
#endif
}

// The quad's texture coordinates as the other clients have them: 0 at the left and the top (GL's y is up).
static const char *quad_vertex =
    "#version 330 core\n"
    "layout(location = 0) in vec2 position;\n"
    "out vec2 uv;\n"
    "void main() {\n"
    "    gl_Position = vec4(position, 0.0, 1.0);\n"
    "    uv = vec2(position.x * 0.5 + 0.5, 0.5 - position.y * 0.5);\n"
    "}\n";
static const char *instance_vertex =
    "#version 330 core\n"
    "layout(location = 0) in vec2 position;\n"
    "layout(location = 1) in vec4 rectangle;\n"
    "layout(location = 2) in vec4 instance_tint;\n"
    "out vec2 uv;\n"
    "flat out vec4 tint;\n"
    "void main() {\n"
    "    vec2 p = rectangle.xy + position * rectangle.zw;\n"
    "    gl_Position = vec4(p, 0.0, 1.0);\n"
    "    uv = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);\n"
    "    tint = instance_tint;\n"
    "}\n";
static const char *tile_fragment =
    "#version 330 core\n"
    "uniform sampler2D tile;\n"
    "in vec2 uv;\n"
    "out vec4 color;\n"
    "void main() { color = texture(tile, uv); }\n";
static const char *block_fragment =
    "#version 330 core\n"
    "uniform sampler2D tile;\n"
    "layout(std140) uniform Material { vec4 reserved; vec4 tint; };\n"
    "in vec2 uv;\n"
    "out vec4 color;\n"
    "void main() { color = texture(tile, uv) * tint; }\n";
static const char *instance_fragment =
    "#version 330 core\n"
    "uniform sampler2D tile;\n"
    "in vec2 uv;\n"
    "flat in vec4 tint;\n"
    "out vec4 color;\n"
    "void main() { color = texture(tile, uv) * tint; }\n";

static GLuint program_of(const char *vertex_text, const char *fragment_text) {
    GLuint program = glCreateProgram();
    const char *texts[2] = {vertex_text, fragment_text};
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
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

static GLuint buffer_of(GLenum target, size_t size, const void *data) {
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(target, buffer);
    glBufferData(target, (GLsizeiptr)size, data, GL_STATIC_DRAW);
    return buffer;
}

// A 32x32 texture and a framebuffer object of it, left bound.
static GLuint target_of(GLuint *framebuffer) {
    GLuint target = 0;
    glGenTextures(1, &target);
    glBindTexture(GL_TEXTURE_2D, target);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, *framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    return target;
}

// What the threads share.
static GLuint quad, quad_indices, textures[2], tile_program;
static unsigned draw_count, thread_count, frame_count;

static void scissor(const SceneBatch *batch) {
    glScissor((GLint)batch->x, (GLint)(height - batch->y - batch->h), (GLsizei)batch->w, (GLsizei)batch->h);
}

static void begin_frame(GLuint framebuffer) {
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glClear(GL_COLOR_BUFFER_BIT);
}

// GL's rows from the bottom, as tile.h's from the top.
static void read_target(uint8_t *image) {
    static uint8_t pixels[width * height * 4];
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (unsigned y = 0; y < height; y++) memcpy(image + y * width * 4, pixels + (height - 1 - y) * width * 4, width * 4);
}

// The threads scene. The main thread times each frame between three meetings of all threads: started, recorded and
// submitted. Meetings spin (the workers wait nowhere else), so a thread's wakeup is not measured as its recording.
typedef struct { atomic_uint arrived, round; } Meeting;
static Meeting meeting;
static void meet(void) {
    unsigned round = atomic_load(&meeting.round);
    if (atomic_fetch_add(&meeting.arrived, 1) == thread_count) {   // the workers and the main thread
        atomic_store(&meeting.arrived, 0);
        atomic_fetch_add(&meeting.round, 1);
        return;
    }
    for (unsigned spins = 0; atomic_load(&meeting.round) == round; spins++) if (spins > 100000) sched_yield();
}

typedef struct { unsigned index; Context context; GLuint target; pthread_t thread; } Worker;

static void *work(void *argument) {
    Worker *worker = argument;
    make_current(worker->context);
    GLuint array = 0, framebuffer = 0;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    worker->target = target_of(&framebuffer);
    glUseProgram(tile_program);
    glClearColor(0, 0, 0, 1);
    const unsigned first = worker->index * draw_count / thread_count, last = (worker->index + 1) * draw_count / thread_count;
    for (unsigned frame = 0; frame < frame_count; frame++) {
        meet();
        begin_frame(framebuffer);
        glEnable(GL_SCISSOR_TEST);
        for (unsigned i = first; i < last; i++) {
            SceneBatch batch = scene_batch(Threaded, cells, i % cells);
            glBindBuffer(GL_ARRAY_BUFFER, quad);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
            glEnableVertexAttribArray(0);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, quad_indices);
            glBindTexture(GL_TEXTURE_2D, textures[batch.texture]);
            scissor(&batch);
            glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL);
        }
        meet();
        glFlush();
        meet();
        glFinish();
    }
    EXPECT(glGetError() == GL_NO_ERROR);
    meet();   // every frame finished: the main thread reads the targets
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &array);
#ifdef TEZHIP_SCENE_APPLE_GL
    make_current(NULL);
#else
    make_current(EGL_NO_CONTEXT);
#endif
    return NULL;
}

static void run_threads(Context context, int timing, uint8_t *image) {
    Worker workers[thread_limit];
    for (unsigned t = 0; t < thread_count; t++) workers[t] = (Worker){.index = t, .context = make_context(context)};
    for (unsigned t = 0; t < thread_count; t++) EXPECT(pthread_create(&workers[t].thread, NULL, work, &workers[t]) == 0);
    for (unsigned frame = 0; frame < frame_count; frame++) {
        meet();
        uint64_t begin = sample_ticks();
        meet();
        uint64_t recorded = sample_ticks();
        meet();
        uint64_t submitted = sample_ticks();
        if (timing) frame_sample(route, draw_count, frame, begin, recorded, submitted);
    }
    meet();
    for (unsigned t = 0; t < thread_count; t++) EXPECT(pthread_join(workers[t].thread, NULL) == 0);
    // Each cell from the thread that drew it (the first, where the draws repeat the grid).
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    for (unsigned t = 0; t < thread_count; t++) {
        uint8_t part[width * height * 4];
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, workers[t].target, 0);
        EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        read_target(part);
        for (unsigned i = t * draw_count / thread_count; i < (t + 1) * draw_count / thread_count && i < cells; i++) {
            SceneBatch batch = scene_batch(Threaded, cells, i);
            for (unsigned y = 0; y < batch.h; y++) {
                const size_t at = ((batch.y + y) * width + batch.x) * 4;
                memcpy(image + at, part + at, batch.w * 4);
            }
        }
        glDeleteTextures(1, &workers[t].target);
        destroy_context(workers[t].context);
    }
    glDeleteFramebuffers(1, &framebuffer);
}

int main(int argc, char **argv) {
    EXPECT(argc == 1 || argc == 2);
    const int timing = argc == 2;
    draw_count = timing ? (unsigned)strtoul(argv[1], NULL, 10) : cells;
    const enum SceneMode scene = scene_mode();
    EXPECT(scene == UniformRanges || scene == MappedRanges || scene == VertexArrays || scene == Instanced || scene == Threaded);
    batch_count(scene, draw_count);   // 256 draws, or a multiple for threads
    EXPECT(draw_count > 0 && draw_count <= 65536);
    const char *threads_wanted = getenv("TEZHIP_SCENE_THREADS");
    thread_count = threads_wanted ? (unsigned)atoi(threads_wanted) : 4;
    EXPECT(thread_count >= 1 && thread_count <= thread_limit);
    // Timed runs draw 12 frames, or TEZHIP_SCENE_FRAMES's count (for profiling).
    const char *frames_wanted = getenv("TEZHIP_SCENE_FRAMES");
    frame_count = timing ? (frames_wanted && atoi(frames_wanted) > 0 ? (unsigned)atoi(frames_wanted) : 12) : 1;

#ifdef TEZHIP_SCENE_APPLE_GL
    const CGLPixelFormatAttribute attributes[] = {kCGLPFAAccelerated, kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core,
        (CGLPixelFormatAttribute)0};
    GLint formats = 0;
    EXPECT(CGLChoosePixelFormat(attributes, &format, &formats) == kCGLNoError && format != NULL);
    Context context = make_context(NULL);
#else
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    Context context = make_context(EGL_NO_CONTEXT);
#endif
    make_current(context);

    tile_program = program_of(quad_vertex, tile_fragment);
    const GLuint block_program = program_of(quad_vertex, block_fragment), instance_program = program_of(instance_vertex, instance_fragment);
    glUniformBlockBinding(block_program, glGetUniformBlockIndex(block_program, "Material"), 0);

    // A vertex array a cell, each its own attribute and index bindings; every scene but vaos draws from the first.
    GLuint arrays[cells];
    glGenVertexArrays(cells, arrays);
    quad = buffer_of(GL_ARRAY_BUFFER, sizeof vertices, vertices);
    glBindVertexArray(arrays[0]);
    quad_indices = buffer_of(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices);
    for (unsigned i = 0; i < cells; i++) {
        glBindVertexArray(arrays[i]);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
        glEnableVertexAttribArray(0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, quad_indices);
    }

    // Each draw's material, 256 bytes apart (the most a uniform buffer offset may have to be aligned to).
    GLint alignment = 0;
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &alignment);
    EXPECT(alignment > 0 && stride % alignment == 0);
    static uint8_t materials[cells * stride];
    static float instances[cells][4][2][4];   // a rectangle (center and half size) and a tint
    for (unsigned i = 0; i < cells; i++) {
        Material material;
        scene_tint(i, &material);
        memcpy(materials + i * stride, &material, sizeof material);
        SceneBatch batch = scene_batch(scene, cells, i);
        for (unsigned k = 0; k < 4; k++) {
            float *at = instances[i][k][0];
            at[0] = 2 * ((float)(batch.x + k % 2) + 0.5f) / width - 1;
            at[1] = 1 - 2 * ((float)(batch.y + k / 2) + 0.5f) / height;
            at[2] = 1.0f / width;
            at[3] = 1.0f / height;
            memcpy(instances[i][k][1], material.rgba, sizeof material.rgba);
        }
    }
    const GLuint material_buffer = buffer_of(GL_UNIFORM_BUFFER, sizeof materials, scene == MappedRanges ? NULL : materials);
    const GLuint instance_buffer = buffer_of(GL_ARRAY_BUFFER, sizeof instances, instances);
    if (scene == Instanced) {
        glBindVertexArray(arrays[0]);
        for (GLuint k = 1; k <= 2; k++) {
            glEnableVertexAttribArray(k);
            glVertexAttribDivisor(k, 1);
        }
    }

    // The two 2x2 tile textures (tile.h's RGBA texels; GL's first row is the image's top, at v = 0).
    glGenTextures(2, textures);
    for (int t = 0; t < 2; t++) {
        glBindTexture(GL_TEXTURE_2D, textures[t]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, tiles[t]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glClearColor(0, 0, 0, 1);
    static uint8_t image[width * height * 4];

    if (scene == Threaded) {
        // The threads' contexts find the objects complete.
        glFinish();
        EXPECT(glGetError() == GL_NO_ERROR);
        run_threads(context, timing, image);
    } else {
        GLuint framebuffer = 0;
        const GLuint target = target_of(&framebuffer);
        EXPECT(glGetError() == GL_NO_ERROR);
        for (unsigned frame = 0; frame < frame_count; ++frame) {
            uint64_t begin = sample_ticks();
            begin_frame(framebuffer);
            glUseProgram(scene == VertexArrays ? tile_program : scene == Instanced ? instance_program : block_program);
            glBindVertexArray(arrays[0]);
            if (scene != Instanced) glEnable(GL_SCISSOR_TEST);
            if (scene == Instanced) glBindBuffer(GL_ARRAY_BUFFER, instance_buffer);
            if (scene == MappedRanges) {
                glBindBuffer(GL_UNIFORM_BUFFER, material_buffer);
                glBufferData(GL_UNIFORM_BUFFER, sizeof materials, NULL, GL_STREAM_DRAW);
            }
            for (unsigned i = 0; i < cells; ++i) {
                SceneBatch batch = scene_batch(scene, cells, i);
                glBindTexture(GL_TEXTURE_2D, textures[batch.texture]);
                if (scene == Instanced) {
                    const uintptr_t at = i * sizeof instances[0];
                    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof instances[0][0], (const void *)at);
                    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof instances[0][0],
                                          (const void *)(at + sizeof instances[0][0][0]));
                    glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL, 4);
                    continue;
                }
                scissor(&batch);
                if (scene == VertexArrays) glBindVertexArray(arrays[i]);
                if (scene == MappedRanges) {
                    void *to = glMapBufferRange(GL_UNIFORM_BUFFER, (GLintptr)(i * stride), sizeof(Material),
                        GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
                    memcpy(to, materials + i * stride, sizeof(Material));
                    glUnmapBuffer(GL_UNIFORM_BUFFER);
                }
                if (scene != VertexArrays) glBindBufferRange(GL_UNIFORM_BUFFER, 0, material_buffer, (GLintptr)(i * stride), sizeof(Material));
                glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL);
            }
            uint64_t recorded = sample_ticks();
            if (frame == frame_count - 1) read_target(image);
            glFlush();
            uint64_t submitted = sample_ticks();
            glFinish();
            if (timing) frame_sample(route, draw_count, frame, begin, recorded, submitted);
        }
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(1, &target);
    }
    EXPECT(glGetError() == GL_NO_ERROR);
    EXPECT(check_pixels(image, width * 4, cells, scene) == 0);

    glDeleteVertexArrays(cells, arrays);
    glDeleteTextures(2, textures);
    glDeleteProgram(tile_program);
    glDeleteProgram(block_program);
    glDeleteProgram(instance_program);
    const GLuint buffers[] = {quad, quad_indices, material_buffer, instance_buffer};
    glDeleteBuffers(4, buffers);
#ifdef TEZHIP_SCENE_APPLE_GL
    make_current(NULL);
    destroy_context(context);
    CGLDestroyPixelFormat(format);
#else
    make_current(EGL_NO_CONTEXT);
    destroy_context(context);
    EXPECT(eglTerminate(display));
#endif
    if (!timing) printf("%s %s scene: ok\n", route, getenv("TEZHIP_SCENE"));
    return 0;
}
