// GL_KHR_debug in ES 3.1 contexts by its suffixed names and in GL 3.3 core by its own:
// - every error a message with the error for its id, from commands that find it holding the share lock too: the callback here
//   calls GL that takes that lock, and would hang under it;
// - failed compiles and links with their logs; the application's messages, to the callback, or to the log, its limits and order;
// - volume control: the last call that takes a message in decides; groups keep their own and give the last back;
// - labels, which go with their objects' names; the debug flag's context, and one without it, silent until asked.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected %s\n", __FILE__, __LINE__, e, #wanted); exit(1); } } while (0)
#define SAME(got, wanted) do { long g_ = (long)(got), w_ = (long)(wanted); if (g_ != w_) { fprintf(stderr, "%s:%d: %s is %ld, expected %ld\n", __FILE__, __LINE__, #got, g_, w_); exit(1); } } while (0)
#define ARRAY 0x8074            // GL_VERTEX_ARRAY, core's name
#define APP GL_DEBUG_SOURCE_APPLICATION_KHR
#define MARK GL_DEBUG_TYPE_MARKER_KHR
#define NOTE GL_DEBUG_SEVERITY_NOTIFICATION_KHR
#define LOW GL_DEBUG_SEVERITY_LOW_KHR

#define COMMANDS(X) \
    X(PFNGLDEBUGMESSAGECALLBACKKHRPROC, glDebugMessageCallback) X(PFNGLDEBUGMESSAGECONTROLKHRPROC, glDebugMessageControl) \
    X(PFNGLDEBUGMESSAGEINSERTKHRPROC, glDebugMessageInsert) X(PFNGLGETDEBUGMESSAGELOGKHRPROC, glGetDebugMessageLog) \
    X(PFNGLPUSHDEBUGGROUPKHRPROC, glPushDebugGroup) X(PFNGLPOPDEBUGGROUPKHRPROC, glPopDebugGroup) X(PFNGLOBJECTLABELKHRPROC, glObjectLabel) \
    X(PFNGLGETOBJECTLABELKHRPROC, glGetObjectLabel) X(PFNGLOBJECTPTRLABELKHRPROC, glObjectPtrLabel) \
    X(PFNGLGETOBJECTPTRLABELKHRPROC, glGetObjectPtrLabel) X(PFNGLGETPOINTERVKHRPROC, glGetPointerv)
#define DECLARE(type, name) static type p_##name;
COMMANDS(DECLARE)

static struct { int count; GLenum source, type, severity; GLuint id; char text[5000]; const void *user; } last;

static void GL_APIENTRY heard(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar *message, const void *user) {
    EXPECT((size_t)length == strlen(message));
    last.count++;
    last.source = source; last.type = type; last.severity = severity; last.id = id; last.user = user;
    strcpy(last.text, message);
    glIsTexture(1);             // takes the share lock
}

static GLint integer(GLenum pname) { GLint v = -1; glGetIntegerv(pname, &v); return v; }

// One command's error: its flag, and one message naming it.
#define FAILS(command, wanted) do { last.count = 0; command; SAME(last.count, 1); SAME(last.id, wanted); SAME(last.source, GL_DEBUG_SOURCE_API_KHR); \
    SAME(last.type, GL_DEBUG_TYPE_ERROR_KHR); SAME(last.severity, GL_DEBUG_SEVERITY_HIGH_KHR); EXPECT(last.text[0]); ERROR_IS(wanted); } while (0)
#define SENDS(id, count_) do { last.count = 0; p_glDebugMessageInsert(APP, MARK, id, NOTE, -1, "m"); SAME(last.count, count_); } while (0)

static void errors(int es31) {
    GLint v;
    GLuint program = glCreateProgram(), shader = glCreateShader(GL_FRAGMENT_SHADER), texture;
    glGenTextures(1, &texture);
    FAILS(glEnable(0x1234), GL_INVALID_ENUM);
    FAILS(glViewport(0, 0, -1, 1), GL_INVALID_VALUE);
    FAILS(glUseProgram(9999), GL_INVALID_VALUE);
    FAILS(glUseProgram(shader), GL_INVALID_OPERATION);
    FAILS(glUseProgram(program), GL_INVALID_OPERATION);
    FAILS(glLinkProgram(shader), GL_INVALID_OPERATION);
    FAILS(glCompileShader(9999), GL_INVALID_VALUE);
    FAILS(glGetProgramiv(program, 0x1234, &v), GL_INVALID_ENUM);
    FAILS(glAttachShader(program, 9999), GL_INVALID_VALUE);
    FAILS(glDetachShader(program, shader), GL_INVALID_OPERATION);
    FAILS(glGetUniformLocation(program, "x"), GL_INVALID_OPERATION);
    FAILS(glGetActiveUniformBlockiv(program, 3, GL_UNIFORM_BLOCK_BINDING, &v), GL_INVALID_VALUE);
    FAILS(glSamplerParameteri(9999, GL_TEXTURE_MIN_FILTER, GL_NEAREST), GL_INVALID_OPERATION);
    FAILS(glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &v), glGetError());
    FAILS(glBufferData(GL_ARRAY_BUFFER, 4, NULL, GL_STATIC_DRAW), GL_INVALID_OPERATION);
    if (es31) {
        GLuint pipeline, array;
        glGenProgramPipelines(1, &pipeline);
        glGenVertexArrays(1, &array);
        glBindVertexArray(array);
        FAILS(glBindImageTexture(0, 9999, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8), GL_INVALID_VALUE);
        FAILS(glUseProgramStages(pipeline, GL_VERTEX_SHADER_BIT, program), GL_INVALID_OPERATION);
        FAILS(glActiveShaderProgram(pipeline, program), GL_INVALID_OPERATION);
        FAILS(glProgramUniform1i(program, 0, 1), GL_INVALID_OPERATION);
        FAILS(glGetProgramResourceIndex(program, 0x1234, "x"), GL_INVALID_ENUM);
        FAILS(glGetProgramInterfaceiv(program, 0x1234, GL_ACTIVE_RESOURCES, &v), GL_INVALID_ENUM);
        FAILS(glBindVertexBuffer(0, 9999, 0, 4), GL_INVALID_OPERATION);
        FAILS(glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, 0x1234, &v), GL_INVALID_ENUM);
        glBindVertexArray(0);
        glDeleteVertexArrays(1, &array);
        glDeleteProgramPipelines(1, &pipeline);
    }

    // A second error keeps the flag's first and is a message still.
    last.count = 0;
    glEnable(0x1234);
    glViewport(0, 0, -1, 1);
    SAME(last.count, 2);
    SAME(last.id, GL_INVALID_VALUE);
    ERROR_IS(GL_INVALID_ENUM);

    // The compiler's.
    const char *text = "this is no shader";
    glShaderSource(shader, 1, &text, NULL);
    last.count = 0;
    glCompileShader(shader);
    SAME(last.count, 1);
    SAME(last.source, GL_DEBUG_SOURCE_SHADER_COMPILER_KHR);
    char log[5000];
    glGetShaderInfoLog(shader, sizeof log, NULL, log);
    EXPECT(log[0] && !strcmp(log, last.text));
    last.count = 0;
    glLinkProgram(program);
    SAME(last.count, 1);
    glGetProgramInfoLog(program, sizeof log, NULL, log);
    EXPECT(log[0] && !strcmp(log, last.text));
    glDeleteShader(shader);
    glDeleteProgram(program);
    glDeleteTextures(1, &texture);
    NO_ERROR();
}

static void control(void) {
    GLuint ids[2] = {7, 9};
    SENDS(7, 1);
    p_glDebugMessageControl(APP, MARK, GL_DONT_CARE, 2, ids, GL_FALSE);
    SENDS(7, 0); SENDS(8, 1); SENDS(9, 0);
    p_glDebugMessageControl(APP, MARK, GL_DONT_CARE, 1, ids, GL_TRUE);
    SENDS(7, 1); SENDS(9, 0);

    // A group begins with these, changes its own and gives them back.
    last.count = 0;
    p_glPushDebugGroup(APP, 41, 5, "group and more");
    SAME(last.count, 1); SAME(last.type, GL_DEBUG_TYPE_PUSH_GROUP_KHR); SAME(last.id, 41); SAME(last.severity, NOTE);
    EXPECT(!strcmp(last.text, "group"));
    SAME(integer(GL_DEBUG_GROUP_STACK_DEPTH_KHR), 2);
    SENDS(7, 1); SENDS(9, 0);
    p_glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, NOTE, 0, NULL, GL_FALSE);
    SENDS(7, 0); SENDS(8, 0);
    last.count = 0;
    p_glPushDebugGroup(APP, 42, -1, "unheard");
    SAME(last.count, 0);
    p_glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DONT_CARE, 0, NULL, GL_TRUE);
    SENDS(9, 1);
    p_glPopDebugGroup();
    SAME(last.count, 1);        // the marker's alone: the rules below keep the group's end out
    SENDS(8, 0);
    last.count = 0;
    p_glPopDebugGroup();
    SAME(last.count, 1); SAME(last.type, GL_DEBUG_TYPE_POP_GROUP_KHR); SAME(last.id, 41);
    EXPECT(!strcmp(last.text, "group"));
    SENDS(7, 1); SENDS(8, 1); SENDS(9, 0);

    // Low severity is off at first.
    last.count = 0;
    p_glDebugMessageInsert(APP, MARK, 1, LOW, -1, "low");
    SAME(last.count, 0);
    p_glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, LOW, 0, NULL, GL_TRUE);
    p_glDebugMessageInsert(APP, MARK, 1, LOW, -1, "low");
    SAME(last.count, 1);
    p_glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DONT_CARE, 0, NULL, GL_TRUE);
    SENDS(9, 1);

    FAILS(p_glPopDebugGroup(), GL_STACK_UNDERFLOW_KHR);
    int most = integer(GL_MAX_DEBUG_GROUP_STACK_DEPTH_KHR);
    for (int k = 1; k < most; k++) p_glPushDebugGroup(APP, 1, -1, "");
    NO_ERROR();
    FAILS(p_glPushDebugGroup(APP, 1, -1, ""), GL_STACK_OVERFLOW_KHR);
    for (int k = 1; k < most; k++) p_glPopDebugGroup();
    SAME(integer(GL_DEBUG_GROUP_STACK_DEPTH_KHR), 1);
    FAILS(p_glDebugMessageControl(APP, MARK, LOW, 1, ids, GL_TRUE), GL_INVALID_OPERATION);
    FAILS(p_glDebugMessageControl(APP, GL_DONT_CARE, GL_DONT_CARE, 1, ids, GL_TRUE), GL_INVALID_OPERATION);
    FAILS(p_glDebugMessageControl(APP, MARK, GL_DONT_CARE, -1, ids, GL_TRUE), GL_INVALID_VALUE);
    FAILS(p_glDebugMessageControl(0x1234, MARK, GL_DONT_CARE, 0, NULL, GL_TRUE), GL_INVALID_ENUM);
    FAILS(p_glDebugMessageInsert(GL_DEBUG_SOURCE_API_KHR, MARK, 1, NOTE, -1, "x"), GL_INVALID_ENUM);
    FAILS(p_glPushDebugGroup(GL_DEBUG_SOURCE_API_KHR, 1, -1, "x"), GL_INVALID_ENUM);
    char *full = malloc((size_t)integer(GL_MAX_DEBUG_MESSAGE_LENGTH_KHR) + 1);
    memset(full, 'a', (size_t)integer(GL_MAX_DEBUG_MESSAGE_LENGTH_KHR));
    full[integer(GL_MAX_DEBUG_MESSAGE_LENGTH_KHR)] = 0;
    FAILS(p_glDebugMessageInsert(APP, MARK, 1, NOTE, -1, full), GL_INVALID_VALUE);
    last.count = 0;
    p_glDebugMessageInsert(APP, MARK, 1, NOTE, -1, full + 1);
    SAME(last.count, 1);
    EXPECT(!strcmp(last.text, full + 1));
    free(full);
}

static void logged(void) {
    p_glDebugMessageCallback(NULL, NULL);
    char text[64];
    GLenum sources[4], severities[4], types[4];
    GLuint ids[4];
    GLsizei lengths[4];
    int most = integer(GL_MAX_DEBUG_LOGGED_MESSAGES_KHR);
    for (int k = 0; k < most + 5; k++) {
        snprintf(text, sizeof text, "message %d", k);
        p_glDebugMessageInsert(APP, MARK, (GLuint)k, NOTE, -1, text);
    }
    SAME(integer(GL_DEBUG_LOGGED_MESSAGES_KHR), most);
    SAME(integer(GL_DEBUG_NEXT_LOGGED_MESSAGE_LENGTH_KHR), 10);
    // Two of 10 bytes fit in 25.
    SAME(p_glGetDebugMessageLog(4, 25, sources, types, ids, severities, lengths, text), 2);
    EXPECT(!strcmp(text, "message 0") && !strcmp(text + 10, "message 1"));
    SAME(ids[1], 1); SAME(lengths[1], 10); SAME(sources[1], APP); SAME(types[1], MARK); SAME(severities[1], NOTE);
    SAME(p_glGetDebugMessageLog(1, 5, NULL, NULL, NULL, NULL, NULL, text), 0);
    p_glGetDebugMessageLog(1, -1, NULL, NULL, NULL, NULL, NULL, text);
    ERROR_IS(GL_INVALID_VALUE);         // logged itself: there is room for it
    // The rest without their texts, then the error's; messages past the log's limit were dropped.
    for (int k = 2; k < most; k++) { SAME(p_glGetDebugMessageLog(1, 0, NULL, NULL, ids, NULL, NULL, NULL), 1); SAME(ids[0], k); }
    SAME(p_glGetDebugMessageLog(4, 0, sources, NULL, ids, NULL, NULL, NULL), 1);
    SAME(ids[0], GL_INVALID_VALUE); SAME(sources[0], GL_DEBUG_SOURCE_API_KHR);
    SAME(integer(GL_DEBUG_LOGGED_MESSAGES_KHR), 0);
    SAME(integer(GL_DEBUG_NEXT_LOGGED_MESSAGE_LENGTH_KHR), 0);
    NO_ERROR();
}

static void label_is(GLenum kind, GLuint name, const char *wanted) {
    char got[300] = "?";
    GLsizei length = -1;
    p_glGetObjectLabel(kind, name, sizeof got, &length, got);
    NO_ERROR();
    if (strcmp(got, wanted) || (size_t)length != strlen(wanted)) { fprintf(stderr, "label of 0x%x %u is '%s' (%d), expected '%s'\n", kind, name, got, length, wanted); exit(1); }
}

static void labels(int es31) {
    GLuint names[10];
    GLenum kinds[10] = {GL_BUFFER_KHR, GL_TEXTURE, GL_RENDERBUFFER, GL_FRAMEBUFFER, ARRAY, GL_SAMPLER_KHR, GL_QUERY_KHR, GL_SHADER_KHR, GL_PROGRAM_KHR, GL_PROGRAM_PIPELINE_KHR};
    int count = es31 ? 10 : 9;
    char text[300];
    for (int again = 0; again < 2; again++) {
        glGenBuffers(1, &names[0]); glBindBuffer(GL_ARRAY_BUFFER, names[0]);
        glGenTextures(1, &names[1]); glBindTexture(GL_TEXTURE_2D, names[1]);
        glGenRenderbuffers(1, &names[2]); glBindRenderbuffer(GL_RENDERBUFFER, names[2]);
        glGenFramebuffers(1, &names[3]); glBindFramebuffer(GL_FRAMEBUFFER, names[3]);
        glGenVertexArrays(1, &names[4]); glBindVertexArray(names[4]);
        glGenSamplers(1, &names[5]); glBindSampler(0, names[5]);
        glGenQueries(1, &names[6]); glBeginQuery(GL_ANY_SAMPLES_PASSED, names[6]); glEndQuery(GL_ANY_SAMPLES_PASSED);
        names[7] = glCreateShader(GL_VERTEX_SHADER);
        names[8] = glCreateProgram();
        if (es31) { glGenProgramPipelines(1, &names[9]); glBindProgramPipeline(names[9]); }
        NO_ERROR();
        for (int k = 0; k < count; k++) {
            label_is(kinds[k], names[k], "");       // a name used again has none
            snprintf(text, sizeof text, "object %d", k);
            p_glObjectLabel(kinds[k], names[k], -1, text);
        }
        for (int k = 0; k < count; k++) { snprintf(text, sizeof text, "object %d", k); label_is(kinds[k], names[k], text); }
        p_glObjectLabel(GL_BUFFER_KHR, names[0], 3, "abcdef");
        label_is(GL_BUFFER_KHR, names[0], "abc");
        GLsizei length = -1;
        p_glGetObjectLabel(GL_BUFFER_KHR, names[0], 0, &length, NULL);
        SAME(length, 3);
        p_glGetObjectLabel(GL_BUFFER_KHR, names[0], 3, &length, text);
        EXPECT(length == 2 && !strcmp(text, "ab"));
        p_glObjectLabel(GL_BUFFER_KHR, names[0], 0, NULL);
        label_is(GL_BUFFER_KHR, names[0], "");
        p_glObjectLabel(GL_SHADER_KHR, names[8], -1, "a program");
        ERROR_IS(GL_INVALID_VALUE);
        p_glObjectLabel(0x1234, names[0], -1, "x");
        ERROR_IS(GL_INVALID_ENUM);
        memset(text, 'a', sizeof text);
        text[256] = 0;
        p_glObjectLabel(GL_BUFFER_KHR, names[0], -1, text);
        ERROR_IS(GL_INVALID_VALUE);
        p_glObjectLabel(GL_BUFFER_KHR, names[0], -1, text + 1);
        label_is(GL_BUFFER_KHR, names[0], text + 1);
        if (es31) { glBindProgramPipeline(0); glDeleteProgramPipelines(1, &names[9]); }
        glDeleteProgram(names[8]); glDeleteShader(names[7]); glDeleteQueries(1, &names[6]); glDeleteSamplers(1, &names[5]);
        glDeleteVertexArrays(1, &names[4]); glDeleteFramebuffers(1, &names[3]); glDeleteRenderbuffers(1, &names[2]);
        glDeleteTextures(1, &names[1]); glDeleteBuffers(1, &names[0]);
        p_glGetObjectLabel(GL_BUFFER_KHR, names[0], sizeof text, NULL, text);
        ERROR_IS(GL_INVALID_VALUE);
    }
    GLsync sync = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    GLsizei length = -1;
    p_glObjectPtrLabel(sync, -1, "a fence");
    p_glGetObjectPtrLabel(sync, sizeof text, &length, text);
    EXPECT(length == 7 && !strcmp(text, "a fence"));
    NO_ERROR();
    glDeleteSync(sync);
    p_glGetObjectPtrLabel(sync, sizeof text, &length, text);
    ERROR_IS(GL_INVALID_VALUE);
}

static void run(EGLDisplay display, EGLConfig config, int es31, int flagged) {
    EXPECT(eglBindAPI(es31 ? EGL_OPENGL_ES_API : EGL_OPENGL_API));
    EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, es31 ? 1 : 3, EGL_CONTEXT_FLAGS_KHR, flagged ? EGL_CONTEXT_OPENGL_DEBUG_BIT_KHR : 0, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
    EXPECT(context != EGL_NO_CONTEXT);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
    int listed = 0;
    for (GLint k = 0; k < integer(GL_NUM_EXTENSIONS); k++) listed += !strcmp((const char *)glGetStringi(GL_EXTENSIONS, (GLuint)k), "GL_KHR_debug");
    SAME(listed, 1);
#define FIND(type, name) p_##name = (type)eglGetProcAddress(es31 ? #name "KHR" : #name); EXPECT(p_##name);
    COMMANDS(FIND)
    SAME(integer(0x821e /* GL_CONTEXT_FLAGS */) & 2, flagged ? 2 : 0);
    SAME(glIsEnabled(GL_DEBUG_OUTPUT_KHR), flagged);
    SAME(glIsEnabled(GL_DEBUG_OUTPUT_SYNCHRONOUS_KHR), 0);
    void *pointer = &last;
    p_glGetPointerv(GL_DEBUG_CALLBACK_FUNCTION_KHR, &pointer);
    EXPECT(!pointer);
    p_glDebugMessageCallback(heard, &last);
    p_glGetPointerv(GL_DEBUG_CALLBACK_FUNCTION_KHR, &pointer);
    EXPECT(pointer == (void *)heard);
    p_glGetPointerv(GL_DEBUG_CALLBACK_USER_PARAM_KHR, &pointer);
    EXPECT(pointer == &last);
    NO_ERROR();
    if (!flagged) {
        last.count = 0;
        glEnable(0x1234);
        ERROR_IS(GL_INVALID_ENUM);
        SAME(last.count, 0);
        glEnable(GL_DEBUG_OUTPUT_KHR);
    }
    glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS_KHR);
    SAME(glIsEnabled(GL_DEBUG_OUTPUT_SYNCHRONOUS_KHR), 1);
    errors(es31);
    EXPECT(last.user == &last);
    control();
    logged();
    labels(es31);
    glDisable(GL_DEBUG_OUTPUT_KHR);
    p_glDebugMessageCallback(heard, NULL);
    SENDS(1, 0);
    p_glPushDebugGroup(APP, 1, -1, "left open at the context's end");
    p_glObjectLabel(GL_PROGRAM_KHR, glCreateProgram(), -1, "left with the share group");
    NO_ERROR();
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, context));
}

int main(void) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC platform_display = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EXPECT(platform_display);
    EGLDisplay display = platform_display(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
    EXPECT(eglInitialize(display, NULL, NULL));
    static const EGLint want[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR | EGL_OPENGL_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, want, &config, 1, &found) && found == 1);
    for (int flagged = 0; flagged < 2; flagged++) {
        run(display, config, 1, flagged);
        run(display, config, 0, flagged);
    }
    EXPECT(eglTerminate(display));
    printf("debug output, its control, log, groups and labels are GL_KHR_debug's\n");
    return 0;
}
