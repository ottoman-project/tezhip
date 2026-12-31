// Tezhip's fence syncs, occlusion queries and conditional rendering of ES 3.0 and GL 3.3 core. In an ES 3.0 context:
// fences waited for (flushing, timing out before a flush, already
// signaled) with their status and errors; any-samples queries around a draw that passes and one the depth test fails,
// one spanning a pass that a read ends, one without draws, the two any-samples targets refusing to overlap, 9,000 queries
// of alternate results read only after the ring of 8,192 segments wrapped, availability, and the errors. In a 3.3 core
// context: samples passed counted exactly (a quad, a scissored half), and conditional rendering discarding draws and
// clears while its query is 0, with its errors; timer queries: timestamps (glQueryCounter, GL_TIMESTAMP) in order
// around a time-elapsed query, a counter and a time-elapsed query begun before the ring of 2,048 timestamps wrapped and
// read after, availability, and the errors.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected 0x%x\n", __FILE__, __LINE__, e, (wanted)); exit(1); } } while (0)
#define W 16
#define H 16
#define GL_SAMPLES_PASSED_ 0x8914
#define GL_QUERY_WAIT_ 0x8E13
#define GL_QUERY_COUNTER_BITS_ 0x8864
#define GL_TIME_ELAPSED_ 0x88BF
#define GL_TIMESTAMP_ 0x8E28
typedef void (*BeginConditionalRender)(GLuint, GLenum);
typedef void (*EndConditionalRender)(void);
typedef void (*GetQueryObjectui64v)(GLuint, GLenum, GLuint64 *);
typedef void (*QueryCounter)(GLuint, GLenum);

static GLint z_location, c_location;

static GLuint program_of(const char *vs_text, const char *fs_text) {
    const char *texts[2] = {vs_text, fs_text};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        GLint compiled = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        EXPECT(compiled);
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "corner");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    glUseProgram(program);
    z_location = glGetUniformLocation(program, "z");
    c_location = glGetUniformLocation(program, "c");
    return program;
}

static void setup(const char *version) {
    GLuint vao = 0, buffer = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    static const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);
    char vs[256], fs[256];
    snprintf(vs, sizeof vs, "%s\nin vec2 corner;\nuniform float z;\nvoid main() { gl_Position = vec4(corner, z, 1.0); }\n", version);
    snprintf(fs, sizeof fs, "%s\n%suniform vec4 c;\nout vec4 o;\nvoid main() { o = c; }\n", version,
        strstr(version, "es") ? "precision highp float;\n" : "");
    program_of(vs, fs);
    glViewport(0, 0, W, H);
    glUniform4f(c_location, 1, 0, 0, 1);
}

// A full quad at depth z (window depth (z + 1) / 2).
static void quad(float z) {
    glUniform1f(z_location, z);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static GLuint result_of(GLuint query) {
    GLuint value = 0;
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &value);
    NO_ERROR();
    return value;
}

static void es3_phase(void) {
    setup("#version 300 es");
    // Fences.
    glClear(GL_COLOR_BUFFER_BIT);
    quad(0);
    GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    EXPECT(fence != NULL && glIsSync(fence));
    // Not flushed: no wait can be satisfied yet.
    EXPECT(glClientWaitSync(fence, 0, 0) == GL_TIMEOUT_EXPIRED);
    GLenum waited = glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 2000000000ull);
    EXPECT(waited == GL_CONDITION_SATISFIED || waited == GL_ALREADY_SIGNALED);
    GLint status = 0, length = 0;
    glGetSynciv(fence, GL_SYNC_STATUS, 1, &length, &status);
    EXPECT(status == GL_SIGNALED && length == 1);
    glGetSynciv(fence, GL_OBJECT_TYPE, 1, NULL, &status);
    EXPECT(status == GL_SYNC_FENCE);
    EXPECT(glClientWaitSync(fence, 0, 0) == GL_ALREADY_SIGNALED);
    glWaitSync(fence, 0, GL_TIMEOUT_IGNORED);
    NO_ERROR();
    glDeleteSync(fence);
    EXPECT(!glIsSync(fence));
    // Nothing recorded since a finish: signaled at once.
    glFinish();
    GLsync idle = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    EXPECT(glClientWaitSync(idle, 0, 0) == GL_ALREADY_SIGNALED);
    glDeleteSync(idle);
    NO_ERROR();
    EXPECT(glFenceSync(GL_ALREADY_SIGNALED, 0) == NULL);
    ERROR_IS(GL_INVALID_ENUM);
    EXPECT(glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 1) == NULL);
    ERROR_IS(GL_INVALID_VALUE);
    EXPECT(glClientWaitSync(fence, 0, 0) == GL_WAIT_FAILED);
    ERROR_IS(GL_INVALID_VALUE);
    GLsync other = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glClientWaitSync(other, 2, 0);
    ERROR_IS(GL_INVALID_VALUE);
    glWaitSync(other, 1, GL_TIMEOUT_IGNORED);
    ERROR_IS(GL_INVALID_VALUE);
    glWaitSync(other, 0, 0);
    ERROR_IS(GL_INVALID_VALUE);
    glDeleteSync(other);
    glDeleteSync(NULL);
    NO_ERROR();
    GLint64 most = -1;
    glGetInteger64v(GL_MAX_SERVER_WAIT_TIMEOUT, &most);
    EXPECT(most == 0);

    // Any samples passed: a quad passing (1), one the depth test fails (0), and one without draws (0).
    GLuint q[4];
    glGenQueries(4, q);
    EXPECT(!glIsQuery(q[0]));
    glEnable(GL_DEPTH_TEST);
    glClearDepthf(0.5f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    // Depth stays 0.5: quads nearer pass, farther fail, whatever was drawn before.
    glDepthMask(GL_FALSE);
    glBeginQuery(GL_ANY_SAMPLES_PASSED, q[0]);
    EXPECT(glIsQuery(q[0]));
    GLint current = 0;
    glGetQueryiv(GL_ANY_SAMPLES_PASSED, GL_CURRENT_QUERY, &current);
    EXPECT((GLuint)current == q[0]);
    quad(-0.5f);
    glEndQuery(GL_ANY_SAMPLES_PASSED);
    glBeginQuery(GL_ANY_SAMPLES_PASSED_CONSERVATIVE, q[1]);
    quad(0.5f);
    glEndQuery(GL_ANY_SAMPLES_PASSED_CONSERVATIVE);
    glBeginQuery(GL_ANY_SAMPLES_PASSED, q[2]);
    glEndQuery(GL_ANY_SAMPLES_PASSED);
    NO_ERROR();
    EXPECT(result_of(q[0]) == 1 && result_of(q[1]) == 0 && result_of(q[2]) == 0);
    // Spanning a pass a read ends: a failing draw, the read, a passing draw.
    glBeginQuery(GL_ANY_SAMPLES_PASSED, q[3]);
    quad(0.5f);
    uint32_t pixel = 0;
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
    quad(-0.5f);
    glEndQuery(GL_ANY_SAMPLES_PASSED);
    GLuint available = 0;
    // Polled as an application would, a millisecond apart, for up to 2 seconds.
    for (int tries = 0; tries < 2000 && !available; tries++) {
        glGetQueryObjectuiv(q[3], GL_QUERY_RESULT_AVAILABLE, &available);
        if (!available) { struct timespec pause = {0, 1000000}; nanosleep(&pause, NULL); }
    }
    EXPECT(available);
    EXPECT(result_of(q[3]) == 1);

    // 9,000 queries, alternately passing and failing, read after the segment ring wrapped.
    enum { many = 9000 };
    static GLuint lots[many];
    glGenQueries(many, lots);
    for (int k = 0; k < many; k++) {
        glBeginQuery(GL_ANY_SAMPLES_PASSED, lots[k]);
        quad(k % 2 ? 0.5f : -0.5f);
        glEndQuery(GL_ANY_SAMPLES_PASSED);
    }
    NO_ERROR();
    for (int k = 0; k < many; k++) {
        GLuint value = result_of(lots[k]);
        if (value != (GLuint)(k % 2 ? 0 : 1)) { fprintf(stderr, "query %d: %u\n", k, value); exit(1); }
    }
    glDeleteQueries(many, lots);

    glBeginQuery(GL_ANY_SAMPLES_PASSED, 0);
    ERROR_IS(GL_INVALID_OPERATION);
    glBeginQuery(GL_ANY_SAMPLES_PASSED, 123456);
    ERROR_IS(GL_INVALID_OPERATION);
    glEndQuery(GL_ANY_SAMPLES_PASSED);
    ERROR_IS(GL_INVALID_OPERATION);
    glBeginQuery(GL_ANY_SAMPLES_PASSED_CONSERVATIVE, q[0]);
    ERROR_IS(GL_INVALID_OPERATION);
    glBeginQuery(GL_ANY_SAMPLES_PASSED, q[0]);
    glBeginQuery(GL_ANY_SAMPLES_PASSED_CONSERVATIVE, q[1]);
    ERROR_IS(GL_INVALID_OPERATION);
    GLuint value = 0;
    glGetQueryObjectuiv(q[0], GL_QUERY_RESULT, &value);
    ERROR_IS(GL_INVALID_OPERATION);
    glEndQuery(GL_ANY_SAMPLES_PASSED);
    glBeginQuery(0x8914, q[2]);
    ERROR_IS(GL_INVALID_ENUM);
    glGetQueryObjectuiv(q[0], GL_QUERY_RESULT_AVAILABLE + 5, &value);
    ERROR_IS(GL_INVALID_ENUM);
    // Core's timer queries are not ES 3.0's.
    glBeginQuery(GL_TIME_ELAPSED_, q[2]);
    ERROR_IS(GL_INVALID_ENUM);
    GLint64 stamp = 0;
    glGetInteger64v(GL_TIMESTAMP_, &stamp);
    ERROR_IS(GL_INVALID_ENUM);
    glDeleteQueries(4, q);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    NO_ERROR();
}

static void core_phase(void) {
    BeginConditionalRender begin_conditional = (BeginConditionalRender)eglGetProcAddress("glBeginConditionalRender");
    EndConditionalRender end_conditional = (EndConditionalRender)eglGetProcAddress("glEndConditionalRender");
    EXPECT(begin_conditional && end_conditional);
    setup("#version 330 core");
    // Samples passed: a quad's 256, a scissored half's 128.
    GLuint q[3];
    glGenQueries(3, q);
    glBeginQuery(GL_SAMPLES_PASSED_, q[0]);
    quad(0);
    glEndQuery(GL_SAMPLES_PASSED_);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, W / 2, H);
    glBeginQuery(GL_SAMPLES_PASSED_, q[1]);
    quad(0);
    glEndQuery(GL_SAMPLES_PASSED_);
    glDisable(GL_SCISSOR_TEST);
    EXPECT(result_of(q[0]) == W * H && result_of(q[1]) == W * H / 2);
    GLint bits = 0;
    glGetQueryiv(GL_SAMPLES_PASSED_, GL_QUERY_COUNTER_BITS_, &bits);
    EXPECT(bits == 64);
    GLuint64 wide = 0;
    GetQueryObjectui64v query_64 = (GetQueryObjectui64v)eglGetProcAddress("glGetQueryObjectui64v");
    EXPECT(query_64 != NULL);
    query_64(q[0], GL_QUERY_RESULT, &wide);
    EXPECT(wide == W * H);

    // Conditional rendering: q[2] counts nothing (the depth test fails everywhere), so draws and clears are discarded.
    glEnable(GL_DEPTH_TEST);
    glClearDepthf(0.0f);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glBeginQuery(GL_SAMPLES_PASSED_, q[2]);
    quad(0);
    glEndQuery(GL_SAMPLES_PASSED_);
    glDisable(GL_DEPTH_TEST);
    begin_conditional(q[2], GL_QUERY_WAIT_);
    NO_ERROR();
    quad(0);
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    const GLfloat white[4] = {1, 1, 1, 1};
    glClearBufferfv(GL_COLOR, 0, white);
    begin_conditional(q[2], GL_QUERY_WAIT_);
    ERROR_IS(GL_INVALID_OPERATION);
    end_conditional();
    uint32_t pixel = 0;
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
    EXPECT(pixel == 0xffff0000u);
    // Its query passing: drawn.
    begin_conditional(q[0], GL_QUERY_WAIT_);
    quad(0);
    end_conditional();
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
    EXPECT(pixel == 0xff0000ffu);
    end_conditional();
    ERROR_IS(GL_INVALID_OPERATION);
    begin_conditional(q[0], 0x1234);
    ERROR_IS(GL_INVALID_ENUM);
    begin_conditional(999, GL_QUERY_WAIT_);
    ERROR_IS(GL_INVALID_VALUE);
    GLuint unused = 0;
    glGenQueries(1, &unused);
    begin_conditional(unused, GL_QUERY_WAIT_);
    ERROR_IS(GL_INVALID_VALUE);
    glBeginQuery(GL_SAMPLES_PASSED_, q[1]);
    begin_conditional(q[1], GL_QUERY_WAIT_);
    ERROR_IS(GL_INVALID_OPERATION);
    glEndQuery(GL_SAMPLES_PASSED_);
    glDeleteQueries(1, &unused);
    glDeleteQueries(3, q);
}

static GLuint64 result_64(GLuint query) {
    static GetQueryObjectui64v query_64;
    if (!query_64) query_64 = (GetQueryObjectui64v)eglGetProcAddress("glGetQueryObjectui64v");
    GLuint64 value = 0;
    query_64(query, GL_QUERY_RESULT, &value);
    NO_ERROR();
    return value;
}

static void timer_phase(void) {
    QueryCounter counter = (QueryCounter)eglGetProcAddress("glQueryCounter");
    BeginConditionalRender begin_conditional = (BeginConditionalRender)eglGetProcAddress("glBeginConditionalRender");
    EXPECT(counter && begin_conditional);
    GLuint t[8];
    glGenQueries(8, t);
    // In order: GL_TIMESTAMP, a counter, a time-elapsed query around 64 quads, a counter, GL_TIMESTAMP.
    GLint64 now0 = 0, now1 = 0;
    glGetInteger64v(GL_TIMESTAMP_, &now0);
    NO_ERROR();
    counter(t[0], GL_TIMESTAMP_);
    glBeginQuery(GL_TIME_ELAPSED_, t[1]);
    for (int k = 0; k < 64; k++) quad(0);
    glEndQuery(GL_TIME_ELAPSED_);
    counter(t[2], GL_TIMESTAMP_);
    NO_ERROR();
    GLuint64 stamp0 = result_64(t[0]), elapsed = result_64(t[1]), stamp2 = result_64(t[2]);
    glGetInteger64v(GL_TIMESTAMP_, &now1);
    NO_ERROR();
    if (!(now0 > 0 && stamp0 >= (GLuint64)now0 && stamp2 > stamp0 && elapsed > 0 && elapsed <= stamp2 - stamp0 &&
            (GLuint64)now1 >= stamp2 && stamp2 - stamp0 < 1000000000ull)) {
        fprintf(stderr, "timestamps %lld %llu (%llu elapsed) %llu %lld\n", (long long)now0, (unsigned long long)stamp0,
            (unsigned long long)elapsed, (unsigned long long)stamp2, (long long)now1);
        exit(1);
    }
    GLuint ready = 0;
    glGetQueryObjectuiv(t[0], GL_QUERY_RESULT_AVAILABLE, &ready);
    EXPECT(ready == 1);
    EXPECT(glIsQuery(t[0]) && glIsQuery(t[1]) && !glIsQuery(t[7]));

    // Availability, polled.
    counter(t[3], GL_TIMESTAMP_);
    GLuint available = 0;
    for (int tries = 0; tries < 2000 && !available; tries++) {
        glGetQueryObjectuiv(t[3], GL_QUERY_RESULT_AVAILABLE, &available);
        if (!available) { struct timespec pause = {0, 1000000}; nanosleep(&pause, NULL); }
    }
    EXPECT(available);
    EXPECT(result_64(t[3]) > stamp2);

    // The ring wraps: a counter and a time-elapsed query begun first, counters a third and two thirds of the way, 2,200
    // counters in all over 8 queries with a quad every 64, then the query's end, read after. Before their slots are
    // used again, the first counter's and the time-elapsed query's begin are read: the counters keep their order, and
    // the time elapsed covers the two counters inside it. Counters with nothing between them may answer one time.
    GLuint ring[8];
    glGenQueries(8, ring);
    counter(t[0], GL_TIMESTAMP_);
    glBeginQuery(GL_TIME_ELAPSED_, t[1]);
    for (int k = 0; k < 2200; k++) {
        if (k == 700) counter(t[4], GL_TIMESTAMP_);
        if (k == 1400) counter(t[5], GL_TIMESTAMP_);
        counter(ring[k % 8], GL_TIMESTAMP_);
        if (k % 64 == 63) quad(0);
    }
    counter(t[6], GL_TIMESTAMP_);
    glEndQuery(GL_TIME_ELAPSED_);
    counter(t[2], GL_TIMESTAMP_);
    NO_ERROR();
    GLuint64 first = result_64(t[0]), third = result_64(t[4]), two_thirds = result_64(t[5]), last = result_64(t[6]);
    GLuint64 span = result_64(t[1]), after = result_64(t[2]), latest = result_64(ring[2199 % 8]);
    if (!(first < third && third < two_thirds && two_thirds < last && latest <= last && last < after && span >= last - third &&
            span <= after - first)) {
        fprintf(stderr, "wrapped: %llu %llu %llu %llu (latest %llu) %llu, %llu elapsed\n", (unsigned long long)first,
            (unsigned long long)third, (unsigned long long)two_thirds, (unsigned long long)last, (unsigned long long)latest,
            (unsigned long long)after, (unsigned long long)span);
        exit(1);
    }
    glDeleteQueries(8, ring);

    counter(t[0], GL_TIME_ELAPSED_);
    ERROR_IS(GL_INVALID_ENUM);
    counter(0, GL_TIMESTAMP_);
    ERROR_IS(GL_INVALID_OPERATION);
    counter(123456, GL_TIMESTAMP_);
    ERROR_IS(GL_INVALID_OPERATION);
    glBeginQuery(GL_TIME_ELAPSED_, t[0]);
    ERROR_IS(GL_INVALID_OPERATION);
    counter(t[1], GL_TIMESTAMP_);
    ERROR_IS(GL_INVALID_OPERATION);
    begin_conditional(t[1], GL_QUERY_WAIT_);
    ERROR_IS(GL_INVALID_OPERATION);
    glBeginQuery(GL_TIME_ELAPSED_, t[7]);
    NO_ERROR();
    counter(t[7], GL_TIMESTAMP_);
    ERROR_IS(GL_INVALID_OPERATION);
    glBeginQuery(GL_TIME_ELAPSED_, t[3]);
    ERROR_IS(GL_INVALID_OPERATION);
    GLint current = -1, bits = 0;
    glGetQueryiv(GL_TIME_ELAPSED_, GL_CURRENT_QUERY, &current);
    EXPECT(current == (GLint)t[7]);
    glGetQueryiv(GL_TIMESTAMP_, GL_CURRENT_QUERY, &current);
    EXPECT(current == 0);
    glGetQueryiv(GL_TIMESTAMP_, GL_QUERY_COUNTER_BITS_, &bits);
    EXPECT(bits == 64);
    glGetQueryiv(GL_TIME_ELAPSED_, GL_QUERY_COUNTER_BITS_, &bits);
    EXPECT(bits == 64);
    glGetQueryiv(GL_ANY_SAMPLES_PASSED, GL_QUERY_COUNTER_BITS_, &bits);
    EXPECT(bits == 1);
    NO_ERROR();
    // Deleted while active: it ends.
    glDeleteQueries(8, t);
    glGetQueryiv(GL_TIME_ELAPSED_, GL_CURRENT_QUERY, &current);
    EXPECT(current == 0);
    NO_ERROR();
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 24, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR | EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);
    const EGLint es3_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    es3_phase();

    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
    core_phase();
    timer_phase();

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_queries: ok");
    return 0;
}
