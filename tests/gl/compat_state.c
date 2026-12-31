// The compatibility profile's contexts, errors and rules, which compat.c's scenes do not show: which requests make
// such contexts, what core contexts refuse of it, every type of the attribute commands, and drawing with instances, base vertices,
// several draws and program objects, those of one shader among them.
#define GL_SILENCE_DEPRECATION
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected 0x%x\n", __FILE__, __LINE__, e, (wanted)); exit(1); } } while (0)
#define NO_ERROR() ERROR_IS(GL_NO_ERROR)
#define NEAR(x, y) EXPECT(fabs((double)(x) - (double)(y)) < 1e-4)
// The commands libGLESv2 does not export, by eglGetProcAddress (libEGL's export of the whole library has them all here).
#define GL(name) ((__typeof__(&gl##name))eglGetProcAddress("gl" #name))
#define CALL(ret, name, ...) ((ret (*)(__VA_ARGS__))eglGetProcAddress("gl" #name))
#define GL_INT_2_10_10_10_REV 0x8D9F
#define GL_CONTEXT_PROFILE_MASK 0x9126
#define GL_NUM_EXTENSIONS 0x821D
#define GL_MAX_ELEMENT_INDEX 0x8D6B
#define GL_CLAMP_VERTEX_COLOR 0x891A
#define GL_CLAMP_FRAGMENT_COLOR 0x891B
#define GL_FIXED_ONLY 0x891D
#define GL_TRANSFORM_FEEDBACK_BUFFER 0x8C8E
#define GL_INTERLEAVED_ATTRIBS 0x8C8C
#define GL_VERTEX_SHADER_BIT 1
#define GL_FRAGMENT_SHADER_BIT 2
#define SIZE 32

static EGLDisplay display;
static EGLConfig config;

static EGLContext context(int major, int minor, int mask, int flags) {
    EGLint a[9], n = 0;
    if (major) { a[n++] = EGL_CONTEXT_MAJOR_VERSION; a[n++] = major; a[n++] = EGL_CONTEXT_MINOR_VERSION; a[n++] = minor; }
    if (mask) { a[n++] = EGL_CONTEXT_OPENGL_PROFILE_MASK; a[n++] = mask; }
    if (flags) { a[n++] = EGL_CONTEXT_FLAGS_KHR; a[n++] = flags; }
    a[n] = EGL_NONE;
    return eglCreateContext(display, config, EGL_NO_CONTEXT, a);
}

static void current(EGLContext c) { EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, c)); }

static void drop(EGLContext c) {
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    EXPECT(eglDestroyContext(display, c));
}

static void target(void) {
    GLuint fb, rb;
    GL(GenFramebuffers)(1, &fb);
    GL(BindFramebuffer)(GL_FRAMEBUFFER, fb);
    GL(GenRenderbuffers)(1, &rb);
    GL(BindRenderbuffer)(GL_RENDERBUFFER, rb);
    GL(RenderbufferStorage)(GL_RENDERBUFFER, GL_RGBA8, SIZE, SIZE);
    GL(FramebufferRenderbuffer)(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
    EXPECT(GL(CheckFramebufferStatus)(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, SIZE, SIZE);
}

static void pixel_is(int line, int x, int y, int r, int g, int b) {
    unsigned char p[4];
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    if (abs(p[0] - r) > 1 || abs(p[1] - g) > 1 || abs(p[2] - b) > 1) {
        fprintf(stderr, "%s:%d: pixel (%d, %d) is %d %d %d, expected %d %d %d\n", __FILE__, line, x, y, p[0], p[1], p[2], r, g, b);
        exit(1);
    }
}
#define PIXEL(...) pixel_is(__LINE__, __VA_ARGS__)

static void test_contexts(void) {
    static const struct { int major, minor, mask, flags, compatible; } requests[] = {
        {0, 0, 0, 0, 1}, {1, 0, 0, 0, 1}, {2, 1, 0, 0, 1}, {3, 0, 0, 0, 1}, {3, 2, EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT, 0, 1}, {3, 3, EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT, 0, 1},
        {4, 1, EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT, 0, 1}, {3, 3, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, 0, 0}, {3, 2, 0, 0, 0},
    };
    for (unsigned k = 0; k < sizeof requests / sizeof requests[0]; k++) {
        EGLContext c = context(requests[k].major, requests[k].minor, requests[k].mask, requests[k].flags);
        if (c == EGL_NO_CONTEXT) { fprintf(stderr, "request %u refused\n", k); exit(1); }
        current(c);
        const char *version = (const char *)glGetString(GL_VERSION);
        if ((strstr(version, "Compatibility Profile") != NULL) != requests[k].compatible) { fprintf(stderr, "request %u: %s\n", k, version); exit(1); }
        GLint mask = 0;
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &mask);
        EXPECT(mask == (requests[k].compatible ? 2 : 1));
        const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
        if (requests[k].compatible) {
            NO_ERROR();
            EXPECT(extensions && strstr(extensions, "GL_ARB_multitexture ") && strstr(extensions, "GL_ARB_vertex_buffer_object"));
        } else ERROR_IS(GL_INVALID_ENUM);
        drop(c);
    }
}

static void test_core_refuses(void) {
    // Core has none of it: the commands, the formats, the primitives and the state.
    EGLContext c = context(3, 3, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, 0);
    current(c);
    GLuint t, v;
    glBegin(GL_TRIANGLES); ERROR_IS(GL_INVALID_OPERATION);
    glVertex3f(0, 0, 0); ERROR_IS(GL_INVALID_OPERATION);
    glEnd(); ERROR_IS(GL_INVALID_OPERATION);
    glLoadIdentity(); ERROR_IS(GL_INVALID_OPERATION);
    glLightf(GL_LIGHT0, GL_CONSTANT_ATTENUATION, 1); ERROR_IS(GL_INVALID_OPERATION);
    glVertexPointer(3, GL_FLOAT, 0, NULL); ERROR_IS(GL_INVALID_OPERATION);
    glEnable(GL_LIGHTING); ERROR_IS(GL_INVALID_ENUM);
    glEnable(GL_TEXTURE_2D); ERROR_IS(GL_INVALID_ENUM);
    glGetFloatv(GL_MODELVIEW_MATRIX, (float[16]){0}); ERROR_IS(GL_INVALID_ENUM);
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_INTENSITY8, 4, 4, 0, GL_RED, GL_UNSIGNED_BYTE, NULL); EXPECT(glGetError() != GL_NO_ERROR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE8, 4, 4, 0, GL_RED, GL_UNSIGNED_BYTE, NULL); EXPECT(glGetError() != GL_NO_ERROR);
    glTexImage2D(GL_TEXTURE_2D, 0, 3, 4, 4, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL); EXPECT(glGetError() != GL_NO_ERROR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP); ERROR_IS(GL_INVALID_ENUM);
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, 1); ERROR_IS(GL_INVALID_ENUM);
    CALL(void, GenVertexArrays, GLsizei, GLuint *)(1, &v);
    CALL(void, BindVertexArray, GLuint)(v);
    glDrawArrays(GL_QUADS, 0, 4); ERROR_IS(GL_INVALID_ENUM);
    drop(c);
}

static void color_is(int line, float r, float g, float b, float a) {
    float v[4];
    glGetFloatv(GL_CURRENT_COLOR, v);
    if (fabsf(v[0] - r) > 1e-4f || fabsf(v[1] - g) > 1e-4f || fabsf(v[2] - b) > 1e-4f || fabsf(v[3] - a) > 1e-4f) {
        fprintf(stderr, "%s:%d: the color is %g %g %g %g, expected %g %g %g %g\n", __FILE__, line, v[0], v[1], v[2], v[3], r, g, b, a);
        exit(1);
    }
}
#define COLOR(...) color_is(__LINE__, __VA_ARGS__)

static void test_types(void) {
    EGLContext c = context(0, 0, 0, 0);
    float v[4];
    current(c);
    COLOR(1, 1, 1, 1);
    glColor3b(127, 0, -127); COLOR(1, 0, -1, 1);
    glColor3s(32767, 0, -32767); COLOR(1, 0, -1, 1);
    glColor3i(2147483647, 0, -2147483647); COLOR(1, 0, -1, 1);
    glColor3d(0.25, 0.5, 0.75); COLOR(0.25f, 0.5f, 0.75f, 1);
    glColor4us(65535, 0, 32768, 65535); COLOR(1, 0, 32768 / 65535.0f, 1);
    glColor4ui(4294967295u, 0, 2147483648u, 0); COLOR(1, 0, 0.5f, 0);
    glColor4ubv((GLubyte[4]){51, 102, 153, 204}); COLOR(0.2f, 0.4f, 0.6f, 0.8f);
    glColor3fv((float[3]){2, -1, 0.5f}); COLOR(2, -1, 0.5f, 1);
    CALL(void, ColorP4ui, GLenum, GLuint)(GL_UNSIGNED_INT_2_10_10_10_REV, 1023u | (3u << 30)); COLOR(1, 0, 0, 1);
    CALL(void, ColorP3ui, GLenum, GLuint)(GL_FLOAT, 0); ERROR_IS(GL_INVALID_ENUM);
    glNormal3s(0, 32767, 0);
    glGetFloatv(GL_CURRENT_NORMAL, v); NEAR(v[1], 1);
    glTexCoord3s(1, 2, 3);
    glGetFloatv(GL_CURRENT_TEXTURE_COORDS, v); NEAR(v[1], 2); NEAR(v[2], 3); NEAR(v[3], 1);
    glMultiTexCoord1i(GL_TEXTURE3, 7);
    glActiveTexture(GL_TEXTURE3);
    glGetFloatv(GL_CURRENT_TEXTURE_COORDS, v); NEAR(v[0], 7); NEAR(v[1], 0); NEAR(v[3], 1);
    glMultiTexCoord1i(GL_TEXTURE0 + 31, 7); ERROR_IS(GL_INVALID_ENUM);
    glSecondaryColor3ub(255, 0, 255);
    glGetFloatv(GL_CURRENT_SECONDARY_COLOR, v); NEAR(v[0], 1); NEAR(v[1], 0);
    glFogCoordd(3.5);
    glGetFloatv(GL_CURRENT_FOG_COORD, v); NEAR(v[0], 3.5);
    glEdgeFlag(GL_FALSE);
    GLboolean flag = 1;
    glGetBooleanv(GL_EDGE_FLAG, &flag); EXPECT(!flag);
    glIndexi(5);
    glGetFloatv(GL_CURRENT_INDEX, v); NEAR(v[0], 5);
    NO_ERROR();
    drop(c);
}

static void test_rules(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    GLint i[4];
    float f[16];
    // What glBegin hides from other commands, which attributes go on through.
    glBegin(GL_TRIANGLES);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glColor3f(1, 0, 0);
    glEnd();
    ERROR_IS(GL_INVALID_OPERATION);
    NO_ERROR();
    COLOR(1, 0, 0, 1);
    glGetIntegerv(GL_MATRIX_MODE, i); EXPECT(i[0] == GL_MODELVIEW);
    glBegin(99); ERROR_IS(GL_INVALID_ENUM);
    glBegin(GL_LINES); glBegin(GL_LINES); glEnd(); ERROR_IS(GL_INVALID_OPERATION);
    // The stacks' ends.
    glGetIntegerv(GL_MAX_MODELVIEW_STACK_DEPTH, i); EXPECT(i[0] >= 32);
    for (int k = 1; k < i[0]; k++) glPushMatrix();
    NO_ERROR();
    glPushMatrix(); ERROR_IS(GL_STACK_OVERFLOW);
    for (int k = 1; k < i[0]; k++) glPopMatrix();
    NO_ERROR();
    glPopMatrix(); ERROR_IS(GL_STACK_UNDERFLOW);
    glMatrixMode(GL_COLOR); EXPECT(glGetError() == GL_INVALID_ENUM);
    glOrtho(0, 0, 0, 1, 0, 1); ERROR_IS(GL_INVALID_VALUE);
    glFrustum(-1, 1, -1, 1, 0, 1); ERROR_IS(GL_INVALID_VALUE);
    glTranslatef(1, 2, 3);
    glGetFloatv(GL_TRANSPOSE_MODELVIEW_MATRIX, f); NEAR(f[3], 1); NEAR(f[11], 3);
    glLoadIdentity();
    // Lights and materials.
    glLightf(GL_LIGHT0 + 8, GL_SPOT_CUTOFF, 1); ERROR_IS(GL_INVALID_ENUM);
    glLightf(GL_LIGHT0, GL_SPOT_CUTOFF, 100); ERROR_IS(GL_INVALID_VALUE);
    glLightf(GL_LIGHT0, GL_SPOT_EXPONENT, 129); ERROR_IS(GL_INVALID_VALUE);
    glLightf(GL_LIGHT0, GL_LINEAR_ATTENUATION, -1); ERROR_IS(GL_INVALID_VALUE);
    glMaterialf(GL_FRONT, GL_SHININESS, 200); ERROR_IS(GL_INVALID_VALUE);
    glMaterialf(GL_FRONT, GL_DIFFUSE, 1); ERROR_IS(GL_INVALID_ENUM);
    glGetMaterialiv(GL_FRONT, GL_DIFFUSE, i); EXPECT(abs(i[0] - (int)(0.8 * 2147483647)) < 1024);
    glGetLightfv(GL_LIGHT0, GL_DIFFUSE, f); NEAR(f[0], 1);
    glGetLightfv(GL_LIGHT1, GL_DIFFUSE, f); NEAR(f[0], 0);
    glShadeModel(GL_LINE); ERROR_IS(GL_INVALID_ENUM);
    glFogf(GL_FOG_DENSITY, -1); ERROR_IS(GL_INVALID_VALUE);
    glFogi(GL_FOG_MODE, GL_NEAREST); ERROR_IS(GL_INVALID_ENUM);
    glAlphaFunc(GL_ONE, 0); ERROR_IS(GL_INVALID_ENUM);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_NEAREST); ERROR_IS(GL_INVALID_ENUM);
    glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE, 3); ERROR_IS(GL_INVALID_VALUE);
    glTexGeni(GL_R, GL_TEXTURE_GEN_MODE, GL_SPHERE_MAP); ERROR_IS(GL_INVALID_ENUM);
    glVertexPointer(1, GL_FLOAT, 0, NULL); ERROR_IS(GL_INVALID_VALUE);
    glNormalPointer(GL_UNSIGNED_BYTE, 0, NULL); ERROR_IS(GL_INVALID_ENUM);
    glColorPointer(4, GL_FLOAT, -4, NULL); ERROR_IS(GL_INVALID_VALUE);
    glEnableClientState(GL_TEXTURE_2D); ERROR_IS(GL_INVALID_ENUM);
    glInterleavedArrays(GL_RGB, 0, NULL); ERROR_IS(GL_INVALID_ENUM);
    glGetIntegerv(GL_MAX_LIGHTS, i); EXPECT(i[0] == 8);
    glGetIntegerv(GL_MAX_TEXTURE_UNITS, i); EXPECT(i[0] >= 2);
    glGetIntegerv(GL_MAX_CLIP_PLANES, i); EXPECT(i[0] >= 6);
    EXPECT(glIsEnabled(GL_DITHER) && !glIsEnabled(GL_LIGHTING));
    glEnable(GL_LIGHT5); EXPECT(glIsEnabled(GL_LIGHT5));
    NO_ERROR();
    // A mask the materials follow: glMaterial of a following color does nothing.
    glColorMaterial(GL_FRONT, GL_DIFFUSE);
    glEnable(GL_COLOR_MATERIAL);
    glColor3f(0.5f, 0, 0);
    glMaterialfv(GL_FRONT, GL_DIFFUSE, (float[4]){0, 1, 0, 1});
    glGetMaterialfv(GL_FRONT, GL_DIFFUSE, f); NEAR(f[0], 0.5); NEAR(f[1], 0);
    // glMaterial between glBegin and glEnd stays after them.
    glDisable(GL_COLOR_MATERIAL);
    glBegin(GL_TRIANGLES);
    glVertex2f(0, 0);
    glMaterialfv(GL_BACK, GL_EMISSION, (float[4]){0, 0.25f, 0, 1});
    glMaterialf(GL_FRONT, GL_SHININESS, 9);
    glVertex2f(1, 0); glVertex2f(0, 1);
    glEnd();
    glGetMaterialfv(GL_BACK, GL_EMISSION, f); NEAR(f[1], 0.25);
    glGetMaterialfv(GL_FRONT, GL_SHININESS, f); NEAR(f[0], 9);
    NO_ERROR();
    drop(c);
}

static const float corners[8][2] = {{-1, -1}, {0, -1}, {0, 0}, {-1, 0}, {0, 0}, {1, 0}, {1, 1}, {0, 1}};

static void test_draws(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    static const unsigned short order[4] = {0, 1, 2, 3};
    static const char *vs = "#version 330 compatibility\nvoid main() { gl_Position = ftransform() + vec4(gl_InstanceID, 0.0, 0.0, 0.0); gl_FrontColor = gl_Color; }";
    static const char *fs = "#version 330 compatibility\nin vec4 gl_Color;\nvoid main() { gl_FragColor = vec4(gl_Color.rgb * 0.5, 1.0); }";
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, corners);
    glClear(GL_COLOR_BUFFER_BIT);
    // Quadrilaterals of two draws, then with a base vertex.
    glColor3f(1, 0, 0);
    glMultiDrawArrays(GL_QUADS, (GLint[2]){0, 4}, (GLsizei[2]){4, 4}, 2);
    PIXEL(4, 4, 255, 0, 0); PIXEL(28, 28, 255, 0, 0); PIXEL(28, 4, 0, 0, 0);
    glColor3f(0, 1, 0);
    CALL(void, DrawElementsBaseVertex, GLenum, GLsizei, GLenum, const void *, GLint)(GL_QUADS, 4, GL_UNSIGNED_SHORT, order, 4);
    PIXEL(4, 4, 255, 0, 0); PIXEL(28, 28, 0, 255, 0);
    // A strip of quadrilaterals and a polygon by glDrawRangeElements.
    glColor3f(0, 0, 1);
    static const unsigned int strip[4] = {0, 1, 3, 2};
    glDrawRangeElements(GL_QUAD_STRIP, 0, 3, 4, GL_UNSIGNED_INT, strip);
    PIXEL(4, 4, 0, 0, 255);
    glColor3f(1, 1, 0);
    glDrawRangeElements(GL_POLYGON, 0, 7, 4, GL_UNSIGNED_SHORT, order);
    PIXEL(4, 4, 255, 255, 0);
    // Too few vertices draw nothing.
    glColor3f(1, 1, 1);
    glDrawArrays(GL_QUADS, 0, 3); glDrawArrays(GL_POLYGON, 0, 2); glDrawArrays(GL_QUAD_STRIP, 0, 3);
    NO_ERROR();
    PIXEL(4, 4, 255, 255, 0);
    // A program object reading the old attributes, from arrays with instances and from glBegin; then fixed function again.
    GLuint p = GL(CreateProgram)();
    GLint ok = 0;
    char log[1024] = "";
    for (int k = 0; k < 2; k++) {
        GLuint s = GL(CreateShader)(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        GL(ShaderSource)(s, 1, k ? &fs : &vs, NULL);
        GL(CompileShader)(s);
        GL(GetShaderiv)(s, GL_COMPILE_STATUS, &ok);
        GL(GetShaderInfoLog)(s, sizeof log, NULL, log);
        if (!ok) { fprintf(stderr, "%s\n", log); exit(1); }
        GL(AttachShader)(p, s);
    }
    GL(LinkProgram)(p);
    GL(GetProgramiv)(p, GL_LINK_STATUS, &ok);
    GL(GetProgramInfoLog)(p, sizeof log, NULL, log);
    if (!ok) { fprintf(stderr, "%s\n", log); exit(1); }
    GL(UseProgram)(p);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(1, 0, 1);
    CALL(void, DrawArraysInstanced, GLenum, GLint, GLsizei, GLsizei)(GL_QUADS, 0, 4, 2);
    PIXEL(4, 4, 128, 0, 128); PIXEL(28, 4, 128, 0, 128); PIXEL(4, 28, 0, 0, 0);
    glBegin(GL_QUADS);
    glColor3f(0, 1, 1);
    for (int k = 0; k < 4; k++) glVertex2f(corners[k][0], corners[k][1] + 1);
    glEnd();
    PIXEL(4, 28, 0, 128, 128);
    GL(UseProgram)(0);
    glRectf(0, 0, 1, 1);
    PIXEL(28, 28, 0, 255, 255);
    // Fixed function has no program to name or to set uniforms of.
    GLint named = 1;
    glGetIntegerv(GL_CURRENT_PROGRAM, &named); EXPECT(named == 0);
    GL(Uniform4f)(0, 9, 9, 9, 9); ERROR_IS(GL_INVALID_OPERATION);
    glRectf(-1, 0, 0, 1);
    PIXEL(4, 28, 0, 255, 255);
    // A color array's last value is not the current color; a disabled one gives the current color.
    static const unsigned char colors[8][3] = {{255, 0, 0}, {255, 0, 0}, {255, 0, 0}, {255, 0, 0}};
    glEnableClientState(GL_COLOR_ARRAY);
    glColorPointer(3, GL_UNSIGNED_BYTE, 0, colors);
    glDrawArrays(GL_QUADS, 0, 4);
    PIXEL(4, 4, 255, 0, 0);
    COLOR(0, 1, 1, 1);
    glDisableClientState(GL_COLOR_ARRAY);
    glDrawArrays(GL_QUADS, 0, 4);
    PIXEL(4, 4, 0, 255, 255);
    // Many small primitives, each its own color, over more than one recording's bytes.
    for (int round = 0; round < 40; round++) for (int y = 0; y < SIZE; y++) for (int x = 0; x < SIZE; x++) {
        glColor3ub((GLubyte)(8 * x), (GLubyte)(8 * y), (GLubyte)(6 * round));
        glRectf(x / 16.0f - 1, y / 16.0f - 1, (x + 1) / 16.0f - 1, (y + 1) / 16.0f - 1);
    }
    PIXEL(3, 5, 24, 40, 234); PIXEL(31, 0, 248, 0, 234);
    NO_ERROR();
    drop(c);
}

static GLuint shader(GLenum stage, const char *text) {
    GLuint s = GL(CreateShader)(stage);
    GLint ok = 0;
    GL(ShaderSource)(s, 1, &text, NULL);
    GL(CompileShader)(s);
    GL(GetShaderiv)(s, GL_COMPILE_STATUS, &ok);
    EXPECT(ok);
    return s;
}

static GLint link(GLuint p) {
    GLint ok = 0;
    GL(LinkProgram)(p);
    GL(GetProgramiv)(p, GL_LINK_STATUS, &ok);
    return ok;
}

// Programs of one shader, whose other stage is fixed function's (tests/gl/compat.c compares their pixels).
static void test_halves(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    GLint named = 0;
    GLuint fs = shader(GL_FRAGMENT_SHADER, "uniform vec4 tint;\nvoid main() { gl_FragColor = gl_Color * tint; }\n");
    GLuint vs = shader(GL_VERTEX_SHADER, "uniform float bright;\nvoid main() { gl_Position = gl_Vertex; gl_FrontColor = vec4(bright, 0.5, 0.0, 1.0); }\n");
    GLuint p = GL(CreateProgram)();
    GL(AttachShader)(p, fs);
    EXPECT(link(p));
    GL(UseProgram)(p);
    GLint tint = GL(GetUniformLocation)(p, "tint");
    GL(Uniform4f)(tint, 1, 0.5f, 0, 1);
    glColor3f(1, 1, 1);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 255, 128, 0);
    // The program object is current and takes the uniforms, after a draw as before it.
    glGetIntegerv(GL_CURRENT_PROGRAM, &named); EXPECT(named == (GLint)p);
    GL(Uniform4f)(tint, 0, 1, 1, 1);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 0, 255, 255);
    // Linked again while current, with a vertex shader, and then without the fragment shader.
    GL(AttachShader)(p, vs);
    EXPECT(link(p));
    GL(Uniform4f)(GL(GetUniformLocation)(p, "tint"), 1, 1, 1, 1);
    GL(Uniform1f)(GL(GetUniformLocation)(p, "bright"), 0.25f);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 64, 128, 0);
    glGetIntegerv(GL_CURRENT_PROGRAM, &named); EXPECT(named == (GLint)p);
    CALL(void, DetachShader, GLuint, GLuint)(p, fs);
    EXPECT(link(p));
    GL(Uniform1f)(GL(GetUniformLocation)(p, "bright"), 0.75f);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 191, 128, 0);
    // Deleted while current, it draws on.
    GL(DeleteProgram)(p);
    glRectf(0, 0, 1, 1);
    NO_ERROR();
    PIXEL(28, 28, 191, 128, 0);
    GL(UseProgram)(0);
    EXPECT(!GL(IsProgram)(p));
    glColor3f(0, 0, 1);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 0, 0, 255);
    // An input fixed function's vertices do not give is undefined, and draws.
    p = GL(CreateProgram)();
    GL(AttachShader)(p, shader(GL_FRAGMENT_SHADER, "varying vec4 other;\nvoid main() { gl_FragColor = other; }\n"));
    if (link(p)) {
        GL(UseProgram)(p);
        glRectf(-1, -1, 1, 1);
        NO_ERROR();
    }
    // Neither shader: no program.
    p = GL(CreateProgram)();
    EXPECT(!link(p));
    NO_ERROR();
    drop(c);
}

// Vertex colors past 1: clamped before the fragment shader has them, unless GL_CLAMP_VERTEX_COLOR says not to.
static void test_clamped_colors(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    GLint v = 0;
    GLuint p = GL(CreateProgram)();
    GL(AttachShader)(p, shader(GL_VERTEX_SHADER, "void main() { gl_Position = gl_Vertex; gl_FrontColor = gl_Color * 2.0; }\n"));
    GL(AttachShader)(p, shader(GL_FRAGMENT_SHADER, "void main() { gl_FragColor = gl_Color * 0.5; }\n"));
    EXPECT(link(p));
    GL(UseProgram)(p);
    glColor3f(1, 0.25f, 0);
    glGetIntegerv(GL_CLAMP_VERTEX_COLOR, &v); EXPECT(v == GL_TRUE);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 128, 64, 0);
    CALL(void, ClampColor, GLenum, GLenum)(GL_CLAMP_VERTEX_COLOR, GL_FALSE);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 255, 64, 0);
    CALL(void, ClampColor, GLenum, GLenum)(GL_CLAMP_VERTEX_COLOR, GL_TRUE);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 128, 64, 0);
    glGetIntegerv(GL_CLAMP_FRAGMENT_COLOR, &v); EXPECT(v == GL_FIXED_ONLY);
    CALL(void, ClampColor, GLenum, GLenum)(GL_CLAMP_VERTEX_COLOR, GL_NEAREST); ERROR_IS(GL_INVALID_ENUM);
    NO_ERROR();
    drop(c);
}

// Transform feedback of a vertex shader alone, and what is around the fragment stage of a program pipeline.
static void test_stages_apart(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    GLuint b;
    float got[8] = {0};
    static const char *names[1] = {"twice"};
    GLuint p = GL(CreateProgram)();
    GL(AttachShader)(p, shader(GL_VERTEX_SHADER, "#version 130\nout vec4 twice;\nvoid main() { twice = gl_Vertex * 2.0; gl_FrontColor = gl_Color; gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex; }\n"));
    CALL(void, TransformFeedbackVaryings, GLuint, GLsizei, const char *const *, GLenum)(p, 1, names, GL_INTERLEAVED_ATTRIBS);
    EXPECT(link(p));
    GL(GenBuffers)(1, &b);
    GL(BindBuffer)(GL_TRANSFORM_FEEDBACK_BUFFER, b);
    GL(BufferData)(GL_TRANSFORM_FEEDBACK_BUFFER, 256, NULL, GL_STATIC_DRAW);
    CALL(void, BindBufferBase, GLenum, GLuint, GLuint)(GL_TRANSFORM_FEEDBACK_BUFFER, 0, b);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, corners);
    GL(UseProgram)(p);
    glColor3f(0, 1, 0);
    CALL(void, BeginTransformFeedback, GLenum)(GL_TRIANGLES);
    NO_ERROR();
    glDrawArrays(GL_TRIANGLES, 1, 3);
    CALL(void, EndTransformFeedback, void)();
    NO_ERROR();
    CALL(void, GetBufferSubData, GLenum, GLintptr, GLsizeiptr, void *)(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof got, got);
    // (Host Vulkan captures nothing, a recorded deviation)
    const char *drawn_by = getenv("TEZHIP_GL_TARGET");
    if (!drawn_by || strcmp(drawn_by, "vulkan")) EXPECT(got[0] == 0 && got[1] == -2 && got[3] == 2 && got[4] == 0 && got[5] == 0 && got[7] == 2);
    GL(UseProgram)(0);
    // Two separable programs reading the state in both stages: the matrix, the fog's color, the alpha test.
    static const char *vs = "#version 410 compatibility\nvoid main() { gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex; gl_FrontColor = gl_Color; }\n";
    static const char *fs = "#version 410 compatibility\nvoid main() { gl_FragColor = vec4(gl_Fog.color.rg, gl_Color.b, gl_FragCoord.x < 16.0 ? 0.25 : 0.75); }\n";
    GLuint v = CALL(GLuint, CreateShaderProgramv, GLenum, GLsizei, const char *const *)(GL_VERTEX_SHADER, 1, &vs);
    GLuint f = CALL(GLuint, CreateShaderProgramv, GLenum, GLsizei, const char *const *)(GL_FRAGMENT_SHADER, 1, &fs);
    GLint ok = 0, linked = 0;
    GL(GetProgramiv)(v, GL_LINK_STATUS, &ok);
    GL(GetProgramiv)(f, GL_LINK_STATUS, &linked);
    if (ok && linked) {
        GLuint o;
        CALL(void, GenProgramPipelines, GLsizei, GLuint *)(1, &o);
        CALL(void, UseProgramStages, GLuint, GLbitfield, GLuint)(o, GL_VERTEX_SHADER_BIT, v);
        CALL(void, UseProgramStages, GLuint, GLbitfield, GLuint)(o, GL_FRAGMENT_SHADER_BIT, f);
        CALL(void, BindProgramPipeline, GLuint)(o);
        glClear(GL_COLOR_BUFFER_BIT);
        glFogfv(GL_FOG_COLOR, (float[4]){1, 0.5f, 0, 1});
        glColor3f(0, 0, 1);
        glTranslatef(0, 1, 0);
        glDrawArrays(GL_QUADS, 0, 4);
        PIXEL(4, 28, 255, 128, 255); PIXEL(4, 4, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glFogfv(GL_FOG_COLOR, (float[4]){0, 1, 0, 1});
        glEnable(GL_ALPHA_TEST);
        glAlphaFunc(GL_GREATER, 0.5f);
        glLoadIdentity();
        glDrawArrays(GL_QUADS, 0, 8);
        PIXEL(28, 28, 0, 255, 255); PIXEL(4, 4, 0, 0, 0);
        CALL(void, BindProgramPipeline, GLuint)(0);
        glDisable(GL_ALPHA_TEST);
        glDrawArrays(GL_QUADS, 0, 4);
        PIXEL(4, 4, 0, 0, 255);
    } else {
        char log[1024] = "";
        GL(GetProgramInfoLog)(ok ? f : v, sizeof log, NULL, log);
        fprintf(stderr, "separable programs: %s\n", log);
        exit(1);
    }
    NO_ERROR();
    drop(c);
}

// A program two contexts draw with, each by its own alpha test.
static void test_shared_program(void) {
    EGLContext a = context(0, 0, 0, 0);
    EGLContext b = eglCreateContext(display, config, a, NULL);
    EXPECT(b != EGL_NO_CONTEXT);
    current(a);
    target();
    GLuint p = GL(CreateProgram)();
    GL(AttachShader)(p, shader(GL_FRAGMENT_SHADER, "void main() { gl_FragColor = gl_Color; }\n"));
    GL(AttachShader)(p, shader(GL_VERTEX_SHADER, "void main() { gl_Position = ftransform(); gl_FrontColor = gl_Color; }\n"));
    EXPECT(link(p));
    GL(UseProgram)(p);
    glColor4f(1, 0, 0, 0.5f);
    glRectf(-1, -1, 1, 1);
    glFlush();
    current(b);
    target();
    glClear(GL_COLOR_BUFFER_BIT);
    GL(UseProgram)(p);
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GREATER, 0.6f);
    glColor4f(0, 1, 0, 0.5f);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 0, 0, 0);
    current(a);
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GREATER, 0.4f);
    glColor4f(0, 0, 1, 0.5f);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 0, 0, 255);
    current(b);
    glRectf(-1, -1, 1, 1);
    PIXEL(4, 4, 0, 0, 0);
    NO_ERROR();
    drop(b);
    current(a);
    drop(a);
}

// Display lists: names, errors, what is executed at once, and what is kept of client memory.
static void test_lists(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    GLint i[4];
    GLfloat f[16];
    glGetIntegerv(GL_MAX_LIST_NESTING, i); EXPECT(i[0] >= 64);
    const GLuint a = glGenLists(3), b = glGenLists(1);
    EXPECT(a && b == a + 3 && glIsList(a + 2) && !glIsList(b + 1));
    glDeleteLists(a + 1, 1);
    EXPECT(!glIsList(a + 1));
    EXPECT(glGenLists(2) > b && !glIsList(a + 1) && glGenLists(1) > b);
    EXPECT(glGenLists(0) == 0); NO_ERROR();
    EXPECT(glGenLists(-1) == 0); ERROR_IS(GL_INVALID_VALUE);
    glDeleteLists(1, -1); ERROR_IS(GL_INVALID_VALUE);
    glDeleteLists(1, 0x7fffffff); NO_ERROR();
    EXPECT(!glIsList(a));
    // Errors of the commands themselves.
    glEndList(); ERROR_IS(GL_INVALID_OPERATION);
    glNewList(0, GL_COMPILE); ERROR_IS(GL_INVALID_VALUE);
    glNewList(1, GL_RENDER); ERROR_IS(GL_INVALID_ENUM);
    glCallList(0); ERROR_IS(GL_INVALID_VALUE);
    glCallList(77); NO_ERROR();
    glCallLists(-1, GL_INT, i); ERROR_IS(GL_INVALID_VALUE);
    glCallLists(1, GL_DOUBLE, i); ERROR_IS(GL_INVALID_ENUM);
    // While one is compiled: what is executed, what is refused, and what waits for the call, errors among it.
    glNewList(5, GL_COMPILE);
    glGetIntegerv(GL_LIST_INDEX, i); EXPECT(i[0] == 5);
    glGetIntegerv(GL_LIST_MODE, i); EXPECT(i[0] == GL_COMPILE);
    EXPECT(!glIsList(5));
    glNewList(6, GL_COMPILE); ERROR_IS(GL_INVALID_OPERATION);
    glEnable(GL_LIGHTING); EXPECT(!glIsEnabled(GL_LIGHTING));
    glTranslated(1, 2, 3);
    glGetFloatv(GL_MODELVIEW_MATRIX, f); NEAR(f[12], 0);
    glColor3f(0.25f, 0, 0); COLOR(1, 1, 1, 1);
    glEnable(99);
    glListBase(3);
    glPopMatrix(); glPopMatrix();
    NO_ERROR();
    CALL(void, DrawArraysInstanced, GLenum, GLint, GLsizei, GLsizei)(GL_TRIANGLES, 0, 3, 2); ERROR_IS(GL_INVALID_OPERATION);
    const GLuint made = glGenLists(1); EXPECT(made && glIsList(made));
    // (The context current again, the list goes on.)
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    EXPECT(eglGetCurrentContext() == EGL_NO_CONTEXT);
    current(c);
    EXPECT(eglGetCurrentContext() == c);
    glLightfv(GL_LIGHT3, GL_DIFFUSE, (float[4]){0.5f, 0.25f, 0, 1});
    glEndList();
    NO_ERROR();
    glGetIntegerv(GL_LIST_INDEX, i); EXPECT(i[0] == 0);
    glPushMatrix();
    glCallList(5);
    ERROR_IS(GL_INVALID_ENUM);
    EXPECT(glIsEnabled(GL_LIGHTING)); COLOR(0.25, 0, 0, 1);
    glGetIntegerv(GL_LIST_BASE, i); EXPECT(i[0] == 3);
    glGetLightfv(GL_LIGHT3, GL_DIFFUSE, f); NEAR(f[1], 0.25);
    glGetFloatv(GL_MODELVIEW_MATRIX, f); NEAR(f[12], 0);
    while (glGetError()) {}
    glDisable(GL_LIGHTING);
    glListBase(0);
    // GL_COMPILE_AND_EXECUTE: both, between glBegin and glEnd as outside them.
    glClear(GL_COLOR_BUFFER_BIT);
    glNewList(6, GL_COMPILE_AND_EXECUTE);
    glColor3f(0, 0, 1);
    glBegin(GL_QUADS);
    glVertex2f(-1, -1); glVertex2f(0, -1); glVertex2f(0, 0); glVertex2f(-1, 0);
    glEnable(GL_LIGHTING);
    glEnd();
    ERROR_IS(GL_INVALID_OPERATION);
    COLOR(0, 0, 1, 1);
    PIXEL(4, 4, 0, 0, 255);
    glEndList();
    NO_ERROR();
    glClear(GL_COLOR_BUFFER_BIT);
    PIXEL(4, 4, 0, 0, 0);
    glCallList(6);
    ERROR_IS(GL_INVALID_OPERATION);
    PIXEL(4, 4, 0, 0, 255);
    EXPECT(!glIsEnabled(GL_LIGHTING));
    // Client arrays and indices as they were when the list was compiled.
    float moving[8][2];
    unsigned char red[8][3];
    unsigned short order[4] = {4, 5, 6, 7};
    memcpy(moving, corners, sizeof moving);
    for (int k = 0; k < 8; k++) { red[k][0] = 255; red[k][1] = k < 4 ? 0 : 128; red[k][2] = 0; }
    glEnableClientState(GL_VERTEX_ARRAY); glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, moving); glColorPointer(3, GL_UNSIGNED_BYTE, 0, red);
    glNewList(7, GL_COMPILE);
    glDrawArrays(GL_QUADS, 0, 4);
    glDrawElements(GL_QUADS, 4, GL_UNSIGNED_SHORT, order);
    glDrawArrays(GL_QUADS, -1, 4);
    glDisableClientState(GL_COLOR_ARRAY);
    glEndList();
    NO_ERROR();
    memset(moving, 0, sizeof moving); memset(red, 0, sizeof red); memset(order, 0, sizeof order);
    glDisableClientState(GL_VERTEX_ARRAY);
    glClear(GL_COLOR_BUFFER_BIT);
    glCallList(7);
    ERROR_IS(GL_INVALID_VALUE);
    PIXEL(4, 4, 255, 0, 0); PIXEL(28, 28, 255, 128, 0); PIXEL(28, 4, 0, 0, 0);
    // A texture's pixels, placed by the state of then: the middle two of a row of four, from the second row, over a buffer's.
    static unsigned char pixels[3][4][4];
    for (int y = 0; y < 3; y++) for (int x = 0; x < 4; x++) { pixels[y][x][0] = (unsigned char)(x * 60); pixels[y][x][1] = (unsigned char)(y * 100); pixels[y][x][3] = 255; }
    GLuint t, held;
    glGenTextures(1, &t);
    GL(GenBuffers)(1, &held);
    GL(BindBuffer)(GL_PIXEL_UNPACK_BUFFER, held);
    GL(BufferData)(GL_PIXEL_UNPACK_BUFFER, sizeof pixels, pixels, GL_STATIC_DRAW);
    for (int from = 0; from < 2; from++) {
        if (from) GL(BindBuffer)(GL_PIXEL_UNPACK_BUFFER, 0);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 4); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 1); glPixelStorei(GL_UNPACK_SKIP_ROWS, 1);
        glNewList(8, GL_COMPILE);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, from ? pixels : 0);
        glEnable(GL_TEXTURE_2D);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
        glBegin(GL_QUADS);
        for (int k = 0; k < 4; k++) { glTexCoord2f(corners[k][0] + 1, corners[k][1] + 1); glVertex2f(2 * corners[k][0] + 1, 2 * corners[k][1] + 1); }
        glEnd();
        glDisable(GL_TEXTURE_2D);
        glEndList();
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 7); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 3); glPixelStorei(GL_UNPACK_SKIP_ROWS, 2);
        if (from) memset(pixels, 0, sizeof pixels);
        glCallList(8);
        NO_ERROR();
        PIXEL(4, 4, 60, 100, 0); PIXEL(28, 4, 120, 100, 0); PIXEL(4, 28, 60, 200, 0); PIXEL(28, 28, 120, 200, 0);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, i); EXPECT(i[0] == 7);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    // Lists that call themselves end; one made again while it is called is finished as it was.
    glNewList(9, GL_COMPILE); glTranslatef(1, 0, 0); glCallList(9); glEndList();
    glLoadIdentity();
    glCallList(9);
    glGetFloatv(GL_MODELVIEW_MATRIX, f); EXPECT(f[12] >= 64 && f[12] < 4096);
    glLoadIdentity();
    // A generic attribute, and a program reading it.
    GLuint p = GL(CreateProgram)();
    GL(AttachShader)(p, shader(GL_VERTEX_SHADER, "attribute vec4 paint;\nvarying vec4 v;\nvoid main() { gl_Position = gl_Vertex; v = paint; }\n"));
    GL(AttachShader)(p, shader(GL_FRAGMENT_SHADER, "varying vec4 v;\nvoid main() { gl_FragColor = v; }\n"));
    CALL(void, BindAttribLocation, GLuint, GLuint, const char *)(p, 3, "paint");
    EXPECT(link(p));
    glNewList(10, GL_COMPILE);
    GL(UseProgram)(p);
    CALL(void, VertexAttrib4f, GLuint, GLfloat, GLfloat, GLfloat, GLfloat)(3, 1, 0, 1, 1);
    glRectf(-1, -1, 0, 0);
    glBegin(GL_QUADS);
    for (int k = 4; k < 8; k++) { CALL(void, VertexAttrib4f, GLuint, GLfloat, GLfloat, GLfloat, GLfloat)(3, 0, 1, 1, 1); glVertex2fv(corners[k]); }
    glEnd();
    CALL(void, VertexAttrib4f, GLuint, GLfloat, GLfloat, GLfloat, GLfloat)(99, 0, 1, 1, 1);
    GL(UseProgram)(0);
    glEndList();
    NO_ERROR();
    glClear(GL_COLOR_BUFFER_BIT);
    glCallList(10);
    ERROR_IS(GL_INVALID_VALUE);
    PIXEL(4, 4, 255, 0, 255); PIXEL(28, 28, 0, 255, 255);
    // More vertices than 16-bit indices name, in strips; and flat colors by the first vertex convention, drawn as lines too.
    glNewList(11, GL_COMPILE);
    for (int y = 0; y < 300; y++) {
        glBegin(GL_TRIANGLE_STRIP);
        for (int x = 0; x <= 125; x++) for (int k = 0; k < 2; k++) {
            glColor3ub((GLubyte)(2 * x), (GLubyte)(y * 255 / 299), 255);
            glVertex2f(x / 62.5f - 1, (y + k) / 150.0f - 1);
        }
        glEnd();
    }
    glEndList();
    glClear(GL_COLOR_BUFFER_BIT);
    glCallList(11);
    NO_ERROR();
    PIXEL(16, 0, 129, 3, 255); PIXEL(31, 31, 246, 251, 255);
    glNewList(12, GL_COMPILE);
    glBegin(GL_TRIANGLES);
    glColor3f(1, 0, 0); glVertex2f(-1, -1); glColor3f(0, 1, 0); glVertex2f(1, -1); glColor3f(0, 0, 1); glVertex2f(-1, 1);
    glEnd();
    glBegin(GL_TRIANGLE_STRIP);
    glColor3f(1, 1, 0); glVertex2f(1, -1); glColor3f(0, 1, 0); glVertex2f(1, 1); glColor3f(1, 0, 1); glVertex2f(-1, 1);
    glEnd();
    glEndList();
    glShadeModel(GL_FLAT);
    glCallList(12);
    PIXEL(4, 4, 0, 0, 255); PIXEL(28, 28, 255, 0, 255);
    CALL(void, ProvokingVertex, GLenum)(GL_FIRST_VERTEX_CONVENTION);
    glCallList(12);
    PIXEL(4, 4, 255, 0, 0); PIXEL(28, 28, 255, 255, 0);
    CALL(void, ProvokingVertex, GLenum)(GL_LAST_VERTEX_CONVENTION);
    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    glClear(GL_COLOR_BUFFER_BIT);
    glCallList(12);
    PIXEL(6, 6, 0, 0, 0); PIXEL(16, 15, 255, 0, 255);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glShadeModel(GL_SMOOTH);
    NO_ERROR();
    // Lists are the share group's; one compiled here is drawn there, and deleted there is gone here.
    EGLContext d = eglCreateContext(display, config, c, NULL);
    current(d);
    target();
    EXPECT(glIsList(12));
    glCallList(12);
    PIXEL(4, 4, 183, 36, 36);
    // (Its own compiling is its own.)
    glNewList(13, GL_COMPILE); glColor3f(0, 1, 0); glRectf(-1, -1, 1, 1); glEndList();
    glDeleteLists(12, 1);
    NO_ERROR();
    glFinish();
    current(c);
    glClear(GL_COLOR_BUFFER_BIT);
    glCallList(12);
    PIXEL(4, 4, 0, 0, 0);
    glCallList(13);
    PIXEL(4, 4, 0, 255, 0);
    NO_ERROR();
    // A context let go of while it compiles.
    current(d);
    glNewList(14, GL_COMPILE); glBegin(GL_LINES); glVertex2f(0, 0);
    drop(d);
    current(c);
    drop(c);
}

// The attribute stacks: their depth and errors, what Apple's OpenGL does not show (compat.c's `groups`), objects deleted while they are
// saved, and pushes in display lists.
static void test_attributes(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    GLint i[4];
    GLfloat f[4];
    GLint most;
    glGetIntegerv(GL_MAX_ATTRIB_STACK_DEPTH, &most); EXPECT(most >= 16);
    glPopAttrib(); ERROR_IS(GL_STACK_UNDERFLOW);
    glPopClientAttrib(); ERROR_IS(GL_STACK_UNDERFLOW);
    for (int k = 0; k < most; k++) { glColor3f((float)k / 64, 0, 0); glPushAttrib(GL_CURRENT_BIT); }
    NO_ERROR();
    glGetIntegerv(GL_ATTRIB_STACK_DEPTH, i); EXPECT(i[0] == most);
    glPushAttrib(GL_CURRENT_BIT); ERROR_IS(GL_STACK_OVERFLOW);
    for (int k = most - 1; k >= 0; k--) { glColor3f(1, 1, 1); glPopAttrib(); COLOR((float)k / 64, 0, 0, 1); }
    glGetIntegerv(GL_MAX_CLIENT_ATTRIB_STACK_DEPTH, &most); EXPECT(most >= 16);
    for (int k = 0; k < most; k++) glPushClientAttrib(GL_CLIENT_ALL_ATTRIB_BITS);
    NO_ERROR();
    glPushClientAttrib(0); ERROR_IS(GL_STACK_OVERFLOW);
    glGetIntegerv(GL_CLIENT_ATTRIB_STACK_DEPTH, i); EXPECT(i[0] == most);
    for (int k = 0; k < most; k++) glPopClientAttrib();
    glPopClientAttrib(); ERROR_IS(GL_STACK_UNDERFLOW);
    glBegin(GL_POINTS); glPushAttrib(GL_CURRENT_BIT); glEnd(); ERROR_IS(GL_INVALID_OPERATION);
    glGetIntegerv(GL_ATTRIB_STACK_DEPTH, i); EXPECT(i[0] == 0);
    // Unknown bits save nothing.
    glPushAttrib(0x40000000u); glPopAttrib(); NO_ERROR();
    // The stencil reference, and a framebuffer's draw and read buffers: that framebuffer's alone.
    glStencilFunc(GL_EQUAL, 3, 15);
    glPushAttrib(GL_STENCIL_BUFFER_BIT | GL_COLOR_BUFFER_BIT | GL_PIXEL_MODE_BIT);
    glStencilFunc(GL_LESS, 4, 7);
    glDrawBuffer(GL_NONE); glReadBuffer(GL_NONE);
    glPopAttrib();
    glGetIntegerv(GL_STENCIL_REF, i); EXPECT(i[0] == 3);
    glGetIntegerv(GL_DRAW_BUFFER, i); EXPECT(i[0] == GL_COLOR_ATTACHMENT0);
    glGetIntegerv(GL_READ_BUFFER, i); EXPECT(i[0] == GL_COLOR_ATTACHMENT0);
    GLint first; GLuint other;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &first);
    glPushAttrib(GL_COLOR_BUFFER_BIT);
    GL(GenFramebuffers)(1, &other); GL(BindFramebuffer)(GL_FRAMEBUFFER, other);
    glDrawBuffer(GL_NONE);
    glPopAttrib();
    glGetIntegerv(GL_DRAW_BUFFER, i); EXPECT(i[0] == GL_NONE);
    GL(BindFramebuffer)(GL_FRAMEBUFFER, (GLuint)first); GL(DeleteFramebuffers)(1, &other);
    NO_ERROR();
    // Each draw buffer's own masks and blending.
    CALL(void, ColorMaski, GLuint, GLboolean, GLboolean, GLboolean, GLboolean)(1, 0, 1, 0, 1);
    CALL(void, Enablei, GLenum, GLuint)(GL_BLEND, 2);
    glPushAttrib(GL_COLOR_BUFFER_BIT);
    glColorMask(1, 1, 1, 1); glEnable(GL_BLEND);
    glPopAttrib();
    GLboolean b[4];
    CALL(void, GetBooleani_v, GLenum, GLuint, GLboolean *)(GL_COLOR_WRITEMASK, 1, b); EXPECT(!b[0] && b[1] && !b[2] && b[3]);
    EXPECT(CALL(GLboolean, IsEnabledi, GLenum, GLuint)(GL_BLEND, 2) && !CALL(GLboolean, IsEnabledi, GLenum, GLuint)(GL_BLEND, 1));
    glColorMask(1, 1, 1, 1); glDisable(GL_BLEND);
    // Sixteen viewports, one set apart.
    CALL(void, ViewportIndexedf, GLuint, GLfloat, GLfloat, GLfloat, GLfloat)(3, 1, 2, 3, 4);
    if (glGetError() == 0) {
        glPushAttrib(GL_VIEWPORT_BIT);
        glViewport(0, 0, 9, 9);
        glPopAttrib();
        CALL(void, GetFloati_v, GLenum, GLuint, GLfloat *)(GL_VIEWPORT, 3, f); NEAR(f[0], 1); NEAR(f[3], 4);
        CALL(void, GetFloati_v, GLenum, GLuint, GLfloat *)(GL_VIEWPORT, 2, f); NEAR(f[2], SIZE);
    }
    glViewport(0, 0, SIZE, SIZE);
    // The material follows the color after both came back.
    glEnable(GL_COLOR_MATERIAL);
    glColor3f(0.5f, 0, 0);
    glPushAttrib(GL_LIGHTING_BIT);
    glColor3f(0, 0.5f, 0);
    glPopAttrib();
    glGetMaterialfv(GL_FRONT, GL_DIFFUSE, f); NEAR(f[0], 0); NEAR(f[1], 0.5f);
    glDisable(GL_COLOR_MATERIAL);
    // A texture and buffers deleted while they are saved: their bindings come back as none, and the texture's name stays free.
    GLuint t[2], held[2];
    glGenTextures(2, t); GL(GenBuffers)(2, held);
    glBindTexture(GL_TEXTURE_2D, t[0]);
    GL(BindBuffer)(GL_ARRAY_BUFFER, held[0]);
    GL(BufferData)(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexPointer(2, GL_FLOAT, 0, 0); glEnableClientState(GL_VERTEX_ARRAY);
    GL(BindBuffer)(GL_PIXEL_UNPACK_BUFFER, held[1]);
    glPushAttrib(GL_TEXTURE_BIT); glPushClientAttrib(GL_CLIENT_ALL_ATTRIB_BITS);
    glBindTexture(GL_TEXTURE_2D, t[1]);
    glDeleteTextures(1, t); GL(DeleteBuffers)(2, held);
    glPopClientAttrib(); glPopAttrib();
    NO_ERROR();
    EXPECT(!glIsTexture(t[0]) && !GL(IsBuffer)(held[0]));
    glGetIntegerv(GL_TEXTURE_BINDING_2D, i); EXPECT(i[0] == 0);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, i); EXPECT(i[0] == 0);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, i); EXPECT(i[0] == 0);
    EXPECT(glIsEnabled(GL_VERTEX_ARRAY));
    glDisableClientState(GL_VERTEX_ARRAY);
    // Vertex array objects: the one bound comes back with its arrays; a deleted one does not.
    GLuint v[2], data;
    CALL(void, GenVertexArrays, GLsizei, GLuint *)(2, v); GL(GenBuffers)(1, &data);
    CALL(void, BindVertexArray, GLuint)(v[0]);
    GL(BindBuffer)(GL_ARRAY_BUFFER, data); GL(BufferData)(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexPointer(2, GL_FLOAT, 0, 0); glEnableClientState(GL_VERTEX_ARRAY);
    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
    glVertexPointer(3, GL_FLOAT, 24, (void *)8); glDisableClientState(GL_VERTEX_ARRAY);
    CALL(void, BindVertexArray, GLuint)(v[1]);
    glPopClientAttrib();
    glGetIntegerv(0x85B5 /* GL_VERTEX_ARRAY_BINDING */, i); EXPECT(i[0] == (GLint)v[0]);
    glGetIntegerv(GL_VERTEX_ARRAY_SIZE, i); EXPECT(i[0] == 2 && glIsEnabled(GL_VERTEX_ARRAY));
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(0, 1, 1);
    glDrawArrays(GL_QUADS, 0, 8);
    NO_ERROR();
    PIXEL(4, 4, 0, 255, 255); PIXEL(28, 28, 0, 255, 255); PIXEL(4, 28, 0, 0, 0);
    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
    CALL(void, DeleteVertexArrays, GLsizei, const GLuint *)(2, v);
    glPopClientAttrib();
    glGetIntegerv(0x85B5, i); EXPECT(i[0] == 0);
    EXPECT(!glIsEnabled(GL_VERTEX_ARRAY));
    NO_ERROR();
    // In a list: the server's recorded, the client's executed at once; and after a pop the list does not take its own colors for the current one.
    glColor3f(0, 1, 0);
    glNewList(1, GL_COMPILE);
    glColor3f(1, 0, 0);
    glPushAttrib(GL_CURRENT_BIT);
    glColor3f(0, 0, 1);
    glPopAttrib();
    glBegin(GL_QUADS); for (int k = 0; k < 4; k++) glVertex2fv(corners[k]); glEnd();
    glPopAttrib();
    glBegin(GL_QUADS); for (int k = 4; k < 8; k++) { glVertex2fv(corners[k]); if (k == 7) glColor3f(1, 1, 1); } glEnd();
    glPushClientAttrib(0);
    glGetIntegerv(GL_CLIENT_ATTRIB_STACK_DEPTH, i); EXPECT(i[0] == 1);
    glPopClientAttrib();
    glEndList();
    glGetIntegerv(GL_ATTRIB_STACK_DEPTH, i); EXPECT(i[0] == 0);
    glPushAttrib(GL_CURRENT_BIT);
    glClear(GL_COLOR_BUFFER_BIT);
    glCallList(1);
    NO_ERROR();
    PIXEL(4, 4, 255, 0, 0); PIXEL(28, 28, 0, 255, 0);
    // A context let go of with both stacks full of what it bound.
    glBindTexture(GL_TEXTURE_2D, t[1]); GL(BindBuffer)(GL_ARRAY_BUFFER, data);
    for (int k = 0; k < 5; k++) { glPushAttrib(GL_ALL_ATTRIB_BITS); glPushClientAttrib(GL_CLIENT_ALL_ATTRIB_BITS); }
    drop(c);
    // No other profile has them.
    const EGLint core[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3, EGL_NONE};
    c = eglCreateContext(display, config, EGL_NO_CONTEXT, core);
    current(c);
    glPushAttrib(GL_CURRENT_BIT); ERROR_IS(GL_INVALID_OPERATION);
    drop(c);
}

// Outlines (glPolygonMode's GL_LINE) of quadrilaterals: one flat color all around by either convention, nothing along the diagonals,
// and a program's own fragment shader's too (compat.c's `outlines` compares fixed function's with Apple's).
static void test_outlines(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    glShadeModel(GL_FLAT);
    static const float strip[4][2] = {{-0.75f, -0.75f}, {-0.75f, 0.75f}, {0.75f, -0.75f}, {0.75f, 0.75f}};
    const GLuint fs = glCreateShader(GL_FRAGMENT_SHADER), p = glCreateProgram();
    const char *text = "void main() { gl_FragColor = vec4(gl_Color.rg, 1.0, 1.0); }";
    glShaderSource(fs, 1, &text, NULL); glCompileShader(fs); glAttachShader(p, fs); glLinkProgram(p);
    for (int way = 0; way < 12; way++) {
        const int first = way & 1, mode = way / 2 % 3;
        const GLenum modes[3] = {GL_QUADS, GL_QUAD_STRIP, GL_POLYGON};
        CALL(void, ProvokingVertex, GLenum)(first ? 0x8E4D : 0x8E4E);
        glUseProgram(way >= 6 ? p : 0);
        glClear(GL_COLOR_BUFFER_BIT);
        const int flat = mode == 2 || first ? 0 : 3;
        glBegin(modes[mode]);
        for (int k = 0; k < 4; k++) {
            glColor3f(k == flat, k != flat, 0);
            glVertex2fv(strip[mode == 1 ? k : k == 0 ? 0 : k == 1 ? 2 : k == 2 ? 3 : 1]);
        }
        glEnd();
        NO_ERROR();
        unsigned char px[SIZE][SIZE][4];
        glReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, px);
        int sides[4] = {0}, within = 0, wrong = 0;
        for (int y = 0; y < SIZE; y++) for (int x = 0; x < SIZE; x++) {
            if (!(px[y][x][0] | px[y][x][1] | px[y][x][2])) continue;
            if (px[y][x][0] != 255 || px[y][x][1] != 0 || px[y][x][2] != (way >= 6 ? 255 : 0)) wrong++;
            if (y > 8 && y < 24) { if (x < 6) sides[0]++; else if (x > 25) sides[1]++; else within++; }
            else if (x > 8 && x < 24) { if (y < 6) sides[2]++; else if (y > 25) sides[3]++; else within++; }
        }
        if (within || wrong || sides[0] < 15 || sides[1] < 15 || sides[2] < 15 || sides[3] < 15) fprintf(stderr, "outline %d: within %d, wrong %d, sides %d %d %d %d\n", way, within, wrong, sides[0], sides[1], sides[2], sides[3]);
        EXPECT(!within && !wrong && sides[0] >= 15 && sides[1] >= 15 && sides[2] >= 15 && sides[3] >= 15);
    }
    drop(c);
}

static GLenum error_of_draw(int w, int h, GLenum format, GLenum type) {
    static const unsigned char bytes[4096];
    glDrawPixels(w, h, format, type, bytes);
    return glGetError();
}

// What glDrawPixels, glBitmap and glCopyPixels draw where Apple's OpenGL draws otherwise, and from where: buffers, lists.
static void test_pixels(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    GLuint depth;
    GL(GenRenderbuffers)(1, &depth);
    // Without a depth or stencil buffer there is nowhere for theirs.
    EXPECT(error_of_draw(4, 4, GL_DEPTH_COMPONENT, GL_FLOAT) == GL_INVALID_OPERATION);
    EXPECT(error_of_draw(4, 4, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE) == GL_INVALID_OPERATION);
    glCopyPixels(0, 0, 4, 4, GL_DEPTH); ERROR_IS(GL_INVALID_OPERATION);
    glCopyPixels(0, 0, 4, 4, GL_STENCIL); ERROR_IS(GL_INVALID_OPERATION);
    GL(BindRenderbuffer)(GL_RENDERBUFFER, depth);
    GL(RenderbufferStorage)(GL_RENDERBUFFER, 0x88F0 /* GL_DEPTH24_STENCIL8 */, SIZE, SIZE);
    GL(FramebufferRenderbuffer)(GL_FRAMEBUFFER, 0x821A /* GL_DEPTH_STENCIL_ATTACHMENT */, GL_RENDERBUFFER, depth);
    EXPECT(error_of_draw(4, 4, GL_RGBA, GL_BITMAP) == GL_INVALID_ENUM);
    EXPECT(error_of_draw(4, 4, 0x1234, GL_UNSIGNED_BYTE) == GL_INVALID_ENUM);
    EXPECT(error_of_draw(4, 4, GL_RGBA, 0x1234) == GL_INVALID_ENUM);
    EXPECT(error_of_draw(-1, 4, GL_RGBA, GL_UNSIGNED_BYTE) == GL_INVALID_VALUE);
    EXPECT(error_of_draw(4, 4, GL_RGBA, GL_UNSIGNED_SHORT_5_6_5) == GL_INVALID_OPERATION);
    EXPECT(error_of_draw(4, 4, 0x8D99 /* 0x8D99 */, GL_UNSIGNED_BYTE) == GL_INVALID_OPERATION);
    EXPECT(error_of_draw(4, 4, GL_RGBA, GL_UNSIGNED_BYTE) == 0);
    glBitmap(-1, 1, 0, 0, 0, 0, NULL); ERROR_IS(GL_INVALID_VALUE);
    glCopyPixels(0, 0, -1, 1, GL_COLOR); ERROR_IS(GL_INVALID_VALUE);
    glCopyPixels(0, 0, 1, 1, GL_RGBA); ERROR_IS(GL_INVALID_ENUM);
    glBegin(GL_POINTS); glRasterPos2f(0, 0); glEnd(); ERROR_IS(GL_INVALID_OPERATION);
    glBegin(GL_POINTS); glBitmap(1, 1, 0, 0, 0, 0, NULL); glEnd(); ERROR_IS(GL_INVALID_OPERATION);

    // The material's color follows the current one under GL_COLOR_MATERIAL, for the raster position too.
    float v[4];
    static const float down[4] = {0, 0, 1, 0}, none[4] = {0, 0, 0, 1};
    glEnable(GL_LIGHTING); glEnable(GL_LIGHT0); glLightfv(GL_LIGHT0, GL_POSITION, down); glLightModelfv(GL_LIGHT_MODEL_AMBIENT, none);
    glEnable(GL_COLOR_MATERIAL); glNormal3f(0, 0, 1); glColor3f(0.25f, 0.5f, 1); glRasterPos2f(0, 0);
    glGetFloatv(GL_CURRENT_RASTER_COLOR, v); NEAR(v[0], 0.25); NEAR(v[1], 0.5); NEAR(v[2], 1);
    glDisable(GL_LIGHTING); glDisable(GL_COLOR_MATERIAL);

    // Stencil values through the write mask.
    static unsigned char bytes[SIZE * SIZE * 4], out[SIZE * SIZE * 4];
    for (int k = 0; k < SIZE * SIZE * 4; k++) bytes[k] = (unsigned char)(k * 7 + k / 32);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glClearStencil(0xa5); glClear(GL_STENCIL_BUFFER_BIT | GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glStencilMask(0x3c); GL(WindowPos2i)(0, 0); glDrawPixels(SIZE, SIZE, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, bytes); glStencilMask(0xff);
    glReadPixels(0, 0, SIZE, SIZE, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, out);
    for (int k = 0; k < SIZE * SIZE; k++) EXPECT(out[k] == ((bytes[k] & 0x3c) | (0xa5 & ~0x3c)));
    // Every pixel's fragments are its own: exactly, whole images of bytes and floats.
    glDrawPixels(SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    glReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, out);
    EXPECT(!memcmp(bytes, out, sizeof out));
    // From an unpack buffer, whose range is checked; bits from one.
    GLuint buffer;
    GL(GenBuffers)(1, &buffer);
    GL(BindBuffer)(GL_PIXEL_UNPACK_BUFFER, buffer);
    GL(BufferData)(GL_PIXEL_UNPACK_BUFFER, sizeof bytes, bytes, GL_STATIC_DRAW);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawPixels(SIZE, SIZE - 1, GL_RGBA, GL_UNSIGNED_BYTE, (void *)(4 * SIZE)); NO_ERROR();
    glReadPixels(0, 0, SIZE, SIZE - 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
    EXPECT(!memcmp(bytes + 4 * SIZE, out, sizeof out - 4 * SIZE));
    glDrawPixels(SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, (void *)4); ERROR_IS(GL_INVALID_OPERATION);
    glBitmap(32, 32, 0, 0, 0, 0, (void *)(sizeof bytes - 127)); ERROR_IS(GL_INVALID_OPERATION);
    glClear(GL_COLOR_BUFFER_BIT); glColor3f(1, 0, 0); GL(WindowPos2i)(0, 0); glBitmap(32, 1, 0, 0, 0, 0, (void *)4); NO_ERROR();
    for (int k = 0; k < 32; k++) PIXEL(k, 0, bytes[4 + k / 8] >> (7 - k % 8) & 1 ? 255 : 0, 0, 0);
    // A list keeps the pixels it was given, whatever becomes of the buffer; maps too.
    static const float turned[2] = {1, 0};
    glNewList(1, GL_COMPILE);
    GL(WindowPos2i)(2, 3);
    glDrawPixels(4, 4, GL_RGBA, GL_UNSIGNED_BYTE, (void *)64);
    glBitmap(8, 1, 0, 0, 0, 0, (void *)9);
    glEndList(); NO_ERROR();
    GL(BufferSubData)(GL_PIXEL_UNPACK_BUFFER, 0, 1024, out);
    GL(BindBuffer)(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 8); glPixelStorei(GL_UNPACK_LSB_FIRST, 1); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 3);
    glClear(GL_COLOR_BUFFER_BIT); glColor3f(0, 1, 0); glCallList(1); NO_ERROR();
    GLint i[2];
    glGetIntegerv(GL_UNPACK_LSB_FIRST, i); EXPECT(i[0] == 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glPixelStorei(GL_UNPACK_LSB_FIRST, 0); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    PIXEL(4, 5, bytes[64 + 40], bytes[65 + 40], bytes[66 + 40]);
    for (int k = 0; k < 8; k++) if (bytes[9] >> (7 - k) & 1) PIXEL(2 + k, 3, 0, 255, 0);
    glNewList(2, GL_COMPILE); glPixelMapfv(GL_PIXEL_MAP_R_TO_R, 2, turned); glPixelTransferi(GL_MAP_COLOR, 1); glEndList();
    glGetIntegerv(GL_PIXEL_MAP_R_TO_R_SIZE, i); EXPECT(i[0] == 1);
    glCallList(2); glGetPixelMapfv(GL_PIXEL_MAP_R_TO_R, v); NEAR(v[0], 1); NEAR(v[1], 0);
    glPixelTransferi(GL_MAP_COLOR, 0); NO_ERROR();

    // Reads through a transfer, and luminance as the sum of the colors.
    glClearColor(0.2f, 0.3f, 0.1f, 1); glClear(GL_COLOR_BUFFER_BIT);
    glReadPixels(1, 1, 1, 1, GL_LUMINANCE, GL_FLOAT, v); EXPECT(fabs(v[0] - 0.6) < 0.01);
    glPixelTransferf(GL_RED_SCALE, 2); glPixelTransferf(GL_GREEN_BIAS, 0.5f);
    glReadPixels(1, 1, 1, 1, GL_RGBA, GL_FLOAT, v); EXPECT(fabs(v[0] - 0.4) < 0.01 && fabs(v[1] - 0.8) < 0.01 && fabs(v[2] - 0.1) < 0.01);
    glPixelTransferf(GL_RED_SCALE, 1); glPixelTransferf(GL_GREEN_BIAS, 0);

    // Text: every letter drawn once, whatever comes between; more than one of the ring's pieces holds.
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE);
    static const unsigned char dots[4] = {0xaa, 0x55, 0xaa, 0x55};
    glColor3f(0.004f, 0, 0);
    for (int k = 0; k < 200; k++) { GL(WindowPos2i)(8 * (k % 4), 4 * (k / 4 % 8)); glBitmap(8, 4, 0, 0, 0, 0, dots); if (k % 32 == 31) { glColor3f(0.004f, k & 32 ? 0.004f : 0, 0); } }
    glFinish();
    for (int k = 0; k < 32; k++) { const int x = 8 * (k % 4), y = 4 * (k / 4); unsigned char p[4]; glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p); EXPECT(p[0] == (k < 8 ? 7 : 6)); glReadPixels(x + 1, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p); EXPECT(p[0] == 0); }
    glDisable(GL_BLEND);
    // An occlusion query counts pixels' samples; a program of floats draws after them as before.
    GLuint q, n = 0;
    GL(GenQueries)(1, &q);
    GL(BeginQuery)(GL_SAMPLES_PASSED, q); GL(WindowPos2i)(0, 0); glDrawPixels(5, 4, GL_RGBA, GL_UNSIGNED_BYTE, bytes); glBitmap(8, 4, 0, 0, 0, 0, dots); GL(EndQuery)(GL_SAMPLES_PASSED);
    GL(GetQueryObjectuiv)(q, GL_QUERY_RESULT, &n); EXPECT(n == 20 + 16);
    glColor3f(0, 0, 1); glRectf(-1, -1, 1, 1); PIXEL(3, 3, 0, 0, 255);
    glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 0, 0); glDrawPixels(5, 4, GL_RGBA, GL_UNSIGNED_BYTE, bytes); glDisable(GL_SCISSOR_TEST); PIXEL(1, 1, 0, 0, 255);
    glEnable(0x8C89 /* GL_RASTERIZER_DISCARD */); glDrawPixels(5, 4, GL_RGBA, GL_UNSIGNED_BYTE, bytes); glBitmap(8, 4, 0, 0, 0, 0, dots); glDisable(0x8C89); PIXEL(1, 1, 0, 0, 255);
    NO_ERROR();
    drop(c);
}

// The raster position's and the pixels' values: what they start as, read back as, and are after a stack's pop.
static void test_pixel_state(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    float v[4];
    GLint i[4];
    GLboolean b[4];
    glGetFloatv(GL_CURRENT_RASTER_POSITION, v); NEAR(v[0], 0); NEAR(v[3], 1);
    glGetBooleanv(GL_CURRENT_RASTER_POSITION_VALID, b); EXPECT(b[0]);
    glGetFloatv(GL_CURRENT_RASTER_COLOR, v); NEAR(v[0], 1); NEAR(v[3], 1);
    glGetFloatv(GL_ZOOM_X, v); NEAR(v[0], 1);
    glGetFloatv(GL_ALPHA_SCALE, v); NEAR(v[0], 1);
    glGetIntegerv(GL_PIXEL_MAP_I_TO_I_SIZE, i); EXPECT(i[0] == 1);
    glGetIntegerv(GL_MAX_PIXEL_MAP_TABLE, i); EXPECT(i[0] >= 32);
    glRasterPos3f(0.5f, -0.5f, 0.5f);
    glGetFloatv(GL_CURRENT_RASTER_POSITION, v); NEAR(v[0], 24); NEAR(v[1], 8); NEAR(v[2], 0.75);
    glGetFloatv(GL_CURRENT_RASTER_DISTANCE, v); NEAR(v[0], 0.5);
    glBitmap(0, 0, 0, 0, 2.5f, -1, NULL);
    glGetFloatv(GL_CURRENT_RASTER_POSITION, v); NEAR(v[0], 26.5); NEAR(v[1], 7);
    // An invalid position stays where a bitmap finds it.
    glRasterPos2f(2, 0); glGetIntegerv(GL_CURRENT_RASTER_POSITION_VALID, i); EXPECT(!i[0]);
    glGetFloatv(GL_CURRENT_RASTER_POSITION, v); const float at = v[0];
    glBitmap(0, 0, 0, 0, 2.5f, -1, NULL); glGetFloatv(GL_CURRENT_RASTER_POSITION, v); NEAR(v[0], at);
    GL(WindowPos3f)(-7, 5, 2);
    glGetIntegerv(GL_CURRENT_RASTER_POSITION_VALID, i); EXPECT(i[0]);
    glGetFloatv(GL_CURRENT_RASTER_POSITION, v); NEAR(v[0], -7); NEAR(v[2], 1);
    glColor3f(0.5f, 0.25f, 1); glTexCoord2f(3, 4); GL(WindowPos2i)(1, 2);
    glGetFloatv(GL_CURRENT_RASTER_COLOR, v); NEAR(v[1], 0.25);
    glGetFloatv(GL_CURRENT_RASTER_TEXTURE_COORDS, v); NEAR(v[1], 4);
    EXPECT(eglGetProcAddress("glWindowPos2iARB") && strstr((const char *)glGetString(GL_EXTENSIONS), "GL_ARB_window_pos"));

    glPixelTransferf(GL_RED_SCALE, 3); glPixelTransferi(GL_INDEX_SHIFT, -2); glPixelTransferi(GL_MAP_STENCIL, 1); glPixelZoom(2, -3);
    glPushAttrib(GL_PIXEL_MODE_BIT | GL_CURRENT_BIT);
    glPixelTransferf(GL_RED_SCALE, 1); glPixelTransferi(GL_INDEX_SHIFT, 0); glPixelTransferi(GL_MAP_STENCIL, 0); glPixelZoom(1, 1); glRasterPos2f(0, 0);
    glPopAttrib();
    glGetFloatv(GL_RED_SCALE, v); NEAR(v[0], 3); glGetIntegerv(GL_INDEX_SHIFT, i); EXPECT(i[0] == -2); glGetIntegerv(GL_MAP_STENCIL, i); EXPECT(i[0] == 1);
    glGetFloatv(GL_ZOOM_Y, v); NEAR(v[0], -3); glGetFloatv(GL_CURRENT_RASTER_POSITION, v); NEAR(v[0], 1); NEAR(v[1], 2);
    glPixelTransferf(0x1234, 1); ERROR_IS(GL_INVALID_ENUM);

    // Maps: of each type, those of indices a power of two long.
    static const GLuint whole[2] = {0xffffffffu, 0};
    static const GLushort half[3] = {0, 65535, 13107};
    GLuint words[4];
    GLushort shorts[4];
    glPixelMapuiv(GL_PIXEL_MAP_G_TO_G, 2, whole); glPixelMapusv(GL_PIXEL_MAP_B_TO_B, 3, half); NO_ERROR();
    glGetPixelMapfv(GL_PIXEL_MAP_G_TO_G, v); NEAR(v[0], 1); NEAR(v[1], 0);
    glGetPixelMapfv(GL_PIXEL_MAP_B_TO_B, v); NEAR(v[2], 0.2);
    glGetPixelMapusv(GL_PIXEL_MAP_B_TO_B, shorts); EXPECT(shorts[1] == 65535 && shorts[2] == 13107);
    glGetPixelMapuiv(GL_PIXEL_MAP_G_TO_G, words); EXPECT(words[0] == 0xffffffffu && words[1] == 0);
    glPixelMapuiv(GL_PIXEL_MAP_S_TO_S, 3, words); ERROR_IS(GL_INVALID_VALUE);
    glPixelMapuiv(GL_PIXEL_MAP_G_TO_G, 0, words); ERROR_IS(GL_INVALID_VALUE);
    glPixelMapuiv(0x1234, 1, words); ERROR_IS(GL_INVALID_ENUM);
    CALL(void, GetnPixelMapfv, GLenum, GLsizei, GLfloat *)(GL_PIXEL_MAP_B_TO_B, 8, v); ERROR_IS(GL_INVALID_OPERATION);
    CALL(void, GetnPixelMapfv, GLenum, GLsizei, GLfloat *)(GL_PIXEL_MAP_B_TO_B, 12, v); NO_ERROR();
    drop(c);
}

static void test_lines(void) {
    EGLContext c = context(4, 6, EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT, 0);
    current(c);
    target();
    GLint v[4];
    GLfloat f[4];
    // The initial state, and what clamps.
    glGetIntegerv(GL_LINE_STIPPLE_PATTERN, v); EXPECT(v[0] == 0xffff);
    glGetIntegerv(GL_LINE_STIPPLE_REPEAT, v); EXPECT(v[0] == 1);
    glGetIntegerv(GL_POLYGON_MODE, v); EXPECT(v[0] == GL_FILL && v[1] == GL_FILL);
    glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, f); EXPECT(f[0] == 1 && f[1] >= 1);
    const int wide = f[1] >= 8;
    glGetFloatv(GL_SMOOTH_LINE_WIDTH_RANGE, f); EXPECT(f[0] <= 1 && f[1] >= 1);
    glLineStipple(0, 0x1234); glGetIntegerv(GL_LINE_STIPPLE_REPEAT, v); EXPECT(v[0] == 1);
    glLineStipple(1000, 0x1234); glGetIntegerv(GL_LINE_STIPPLE_REPEAT, v); EXPECT(v[0] == 256);
    glPolygonMode(GL_FRONT, GL_LINE); glGetIntegerv(GL_POLYGON_MODE, v); EXPECT(v[0] == GL_LINE && v[1] == GL_FILL);
    glPolygonMode(GL_BACK, GL_POINT); glGetIntegerv(GL_POLYGON_MODE, v); EXPECT(v[0] == GL_LINE && v[1] == GL_POINT);
    NO_ERROR();
    glPolygonMode(GL_FRONT, 0x1234); ERROR_IS(GL_INVALID_ENUM);
    glPolygonMode(0x1234, GL_LINE); ERROR_IS(GL_INVALID_ENUM);
    glBegin(GL_LINES); glLineStipple(1, 1); glEnd(); ERROR_IS(GL_INVALID_OPERATION);

    // The polygon stipple: there and back, by the pixel storage, a buffer, a list and the stacks.
    GLubyte bits[128], got[4 * 40], flipped[128];
    for (int k = 0; k < 128; k++) bits[k] = k * 37 + 11;
    glGetPolygonStipple(got); for (int k = 0; k < 128; k++) EXPECT(got[k] == 0xff);
    glPolygonStipple(bits); memset(got, 0, sizeof got); glGetPolygonStipple(got); EXPECT(!memcmp(got, bits, 128) && !got[128]);
    glPixelStorei(GL_PACK_LSB_FIRST, 1); glGetPolygonStipple(flipped); glPixelStorei(GL_PACK_LSB_FIRST, 0);
    for (int k = 0; k < 128; k++) for (int b = 0; b < 8; b++) EXPECT((flipped[k] >> b & 1) == (bits[k] >> (7 - b) & 1));
    glPixelStorei(GL_UNPACK_LSB_FIRST, 1); glPolygonStipple(flipped); glPixelStorei(GL_UNPACK_LSB_FIRST, 0);
    glGetPolygonStipple(got); EXPECT(!memcmp(got, bits, 128));
    glPixelStorei(GL_PACK_ROW_LENGTH, 40); glPixelStorei(GL_PACK_ALIGNMENT, 1); glPixelStorei(GL_PACK_SKIP_PIXELS, 8); memset(got, 0x55, sizeof got);
    glGetPolygonStipple(got); for (int k = 0; k < 160; k++) EXPECT(got[k] == (k % 5 ? bits[k / 5 * 4 + k % 5 - 1] : 0x55));
    glPixelStorei(GL_PACK_ROW_LENGTH, 0); glPixelStorei(GL_PACK_ALIGNMENT, 4); glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    GLuint buffer, list = glGenLists(1);
    GL(GenBuffers)(1, &buffer);
    GL(BindBuffer)(GL_PIXEL_PACK_BUFFER, buffer); GL(BufferData)(GL_PIXEL_PACK_BUFFER, 144, NULL, GL_STREAM_READ);
    glGetPolygonStipple((GLubyte *)16); NO_ERROR();
    glGetPolygonStipple((GLubyte *)17); ERROR_IS(GL_INVALID_OPERATION);
    GL(GetBufferSubData)(GL_PIXEL_PACK_BUFFER, 16, 128, got); EXPECT(!memcmp(got, bits, 128));
    GL(BindBuffer)(GL_PIXEL_PACK_BUFFER, 0);
    GL(BindBuffer)(GL_PIXEL_UNPACK_BUFFER, buffer); glNewList(list, GL_COMPILE); glPolygonStipple((GLubyte *)16); glLineStipple(3, 0x0f0f); glEndList();
    GL(BindBuffer)(GL_PIXEL_UNPACK_BUFFER, 0); GL(DeleteBuffers)(1, &buffer);
    memset(flipped, 0, 128); glPolygonStipple(flipped);
    glPixelStorei(GL_UNPACK_LSB_FIRST, 1); glCallList(list); glPixelStorei(GL_UNPACK_LSB_FIRST, 0);
    glGetPolygonStipple(got); EXPECT(!memcmp(got, bits, 128));
    glGetIntegerv(GL_LINE_STIPPLE_PATTERN, v); EXPECT(v[0] == 0x0f0f);
    glPushAttrib(GL_LINE_BIT | GL_POLYGON_BIT | GL_POLYGON_STIPPLE_BIT);
    glPolygonStipple(flipped); glLineStipple(2, 1); glLineWidth(7); glPolygonMode(GL_FRONT_AND_BACK, GL_LINE); glEnable(GL_LINE_STIPPLE); glEnable(GL_POLYGON_STIPPLE);
    glPopAttrib();
    glGetPolygonStipple(got); EXPECT(!memcmp(got, bits, 128));
    glGetIntegerv(GL_LINE_STIPPLE_PATTERN, v); EXPECT(v[0] == 0x0f0f);
    glGetIntegerv(GL_LINE_STIPPLE_REPEAT, v); EXPECT(v[0] == 3);
    glGetIntegerv(GL_POLYGON_MODE, v); EXPECT(v[0] == GL_LINE && v[1] == GL_POINT);
    EXPECT(!glIsEnabled(GL_LINE_STIPPLE) && !glIsEnabled(GL_POLYGON_STIPPLE));
    NO_ERROR();

    // The states a special draw changes for a while are the application's after it; indices, instances, and draws a pixel transfer makes.
    static const GLushort order[4] = {0, 1, 2, 3};
    static const GLfloat corners[8] = {-1, -0.5f, 1, -0.5f, 1, 0.5f, -1, 0.5f}, across[4] = {-1, 0, 1, 0};
    glEnableClientState(GL_VERTEX_ARRAY);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); glLineStipple(1, 0xffff);
    glEnable(GL_CULL_FACE); glCullFace(GL_FRONT_AND_BACK); glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(1, 1);
    glColor3f(0, 1, 0);
    if (wide) {
        glLineWidth(8); glVertexPointer(2, GL_FLOAT, 0, across);
        glClear(GL_COLOR_BUFFER_BIT); glDrawElements(GL_LINES, 2, GL_UNSIGNED_SHORT, order); NO_ERROR();
        PIXEL(16, 13, 0, 255, 0); PIXEL(16, 18, 0, 255, 0); PIXEL(16, 10, 0, 0, 0); PIXEL(16, 21, 0, 0, 0);
        glVertexPointer(2, GL_FLOAT, 0, corners);
        glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_QUADS, 0, 4); PIXEL(16, 16, 0, 0, 0);          // (still culled)
        glDisable(GL_CULL_FACE); glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        glClear(GL_COLOR_BUFFER_BIT); glDrawElements(GL_QUADS, 4, GL_UNSIGNED_SHORT, order); NO_ERROR();
        PIXEL(16, 16, 0, 0, 0); PIXEL(16, 8, 0, 255, 0); PIXEL(16, 11, 0, 255, 0); PIXEL(16, 24, 0, 255, 0);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_QUADS, 0, 4); PIXEL(16, 16, 0, 255, 0);
    }
    // A stipple of nothing drops polygons, not lines, and not rectangles of pixels.
    glDisable(GL_CULL_FACE); glPolygonStipple(flipped); glEnable(GL_POLYGON_STIPPLE); glVertexPointer(2, GL_FLOAT, 0, corners);
    glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_QUADS, 0, 4); PIXEL(16, 16, 0, 0, 0);
    static const GLubyte red[4] = {255, 0, 0, 255};
    glRasterPos2f(0, 0); glPixelZoom(4, 4); glDrawPixels(1, 1, GL_RGBA, GL_UNSIGNED_BYTE, red); PIXEL(18, 18, 255, 0, 0);
    glPolygonStipple(bits); glDisable(GL_POLYGON_STIPPLE); glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_QUADS, 0, 4); PIXEL(16, 16, 0, 255, 0);
    NO_ERROR();
    drop(c);
}

// Selection and feedback: their errors, stacks and full buffers, and what is not drawn meanwhile (compat.c compares the values).
static void test_render_modes(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c); target();
    GLuint names[64]; GLfloat fed[64]; GLint v[4]; void *at = NULL;
    EXPECT(glRenderMode(GL_SELECT) == 0); ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(glRenderMode(GL_FEEDBACK) == 0); ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(glRenderMode(GL_FLAT) == 0); ERROR_IS(GL_INVALID_ENUM);
    glSelectBuffer(-1, names); ERROR_IS(GL_INVALID_VALUE);
    glFeedbackBuffer(-1, GL_3D, fed); ERROR_IS(GL_INVALID_VALUE);
    glFeedbackBuffer(64, GL_FLAT, fed); ERROR_IS(GL_INVALID_ENUM);
    glSelectBuffer(64, names); glFeedbackBuffer(64, GL_3D, fed); NO_ERROR();
    glGetIntegerv(GL_SELECTION_BUFFER_SIZE, v); EXPECT(v[0] == 64);
    glGetIntegerv(GL_FEEDBACK_BUFFER_SIZE, v); EXPECT(v[0] == 64);
    glGetIntegerv(GL_FEEDBACK_BUFFER_TYPE, v); EXPECT(v[0] == GL_3D);
    GL(GetPointerv)(GL_SELECTION_BUFFER_POINTER, &at); EXPECT(at == names);
    GL(GetPointerv)(GL_FEEDBACK_BUFFER_POINTER, &at); EXPECT(at == fed);
    // The name stack is selection's alone.
    glPushName(1); glPopName(); glPopName(); glLoadName(3); NO_ERROR();
    glGetIntegerv(GL_NAME_STACK_DEPTH, v); EXPECT(v[0] == 0);
    glClearColor(0, 1, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    EXPECT(glRenderMode(GL_SELECT) == 0);
    glGetIntegerv(GL_RENDER_MODE, v); EXPECT(v[0] == GL_SELECT);
    glSelectBuffer(64, names); ERROR_IS(GL_INVALID_OPERATION);
    glLoadName(1); ERROR_IS(GL_INVALID_OPERATION);
    glPopName(); ERROR_IS(GL_STACK_UNDERFLOW);
    for (int k = 0; k < 64; k++) glPushName((GLuint)k);
    NO_ERROR(); glPushName(9); ERROR_IS(GL_STACK_OVERFLOW);
    glGetIntegerv(GL_NAME_STACK_DEPTH, v); EXPECT(v[0] == 64);
    glInitNames(); glGetIntegerv(GL_NAME_STACK_DEPTH, v); EXPECT(v[0] == 0);
    glBegin(GL_QUADS); glPushName(1); glEnd(); ERROR_IS(GL_INVALID_OPERATION);
    // A record without names, one each of those whose primitives are within, a raster position's.
    glRectf(-1, -1, 1, 1); glPushName(7); glRectf(2, 2, 3, 3); glLoadName(8); glRectf(0, 0, 3, 3); glPushName(9); glRasterPos2f(0, 0); glPopName(); glRasterPos2f(4, 0);
    glEnable(GL_CULL_FACE); glPushName(10); glRectf(1, -1, -1, 1); glDisable(GL_CULL_FACE);
    EXPECT(glRenderMode(GL_RENDER) == 3);
    EXPECT(names[0] == 0 && names[1] == 0x80000000u && names[2] == 0x80000000u && names[3] == 1 && names[6] == 8 && names[7] == 2 && names[10] == 8 && names[11] == 9);
    glGetIntegerv(GL_NAME_STACK_DEPTH, v); EXPECT(v[0] == 0);
    PIXEL(16, 16, 0, 255, 0);
    // Too small a buffer: -1, and what fits is there.
    glSelectBuffer(5, names); names[4] = names[5] = 77; glRenderMode(GL_SELECT); glPushName(5); glPushName(6); glRectf(-1, -1, 1, 1); EXPECT(glRenderMode(GL_RENDER) == 1); EXPECT(names[0] == 2 && names[3] == 5 && names[4] == 6 && names[5] == 77);
    glSelectBuffer(4, names); names[4] = 77; glRenderMode(GL_SELECT); glPushName(5); glPushName(6); glRectf(-1, -1, 1, 1); EXPECT(glRenderMode(GL_RENDER) == -1); EXPECT(names[3] == 5 && names[4] == 77);
    glFeedbackBuffer(8, GL_2D, fed); fed[8] = 77; glRenderMode(GL_FEEDBACK); glFeedbackBuffer(8, GL_2D, fed); ERROR_IS(GL_INVALID_OPERATION);
    glPassThrough(3); glBegin(GL_POLYGON); glVertex2f(-1, -1); glVertex2f(1, -1); glVertex2f(1, 1); glVertex2f(-1, 1); glEnd();
    EXPECT(glRenderMode(GL_RENDER) == -1); EXPECT(fed[0] == GL_PASS_THROUGH_TOKEN && fed[1] == 3 && fed[2] == GL_POLYGON_TOKEN && fed[3] == 4 && fed[4] == 0 && fed[5] == 0 && fed[6] == SIZE && fed[7] == 0 && fed[8] == 77);
    // Flat: the provoking vertex's color.
    glShadeModel(GL_FLAT); glFeedbackBuffer(64, GL_3D_COLOR, fed); glRenderMode(GL_FEEDBACK); glBegin(GL_LINES); glColor3f(1, 0, 0); glVertex2f(0, 0); glColor3f(0, 0, 1); glVertex2f(1, 0); glEnd();
    EXPECT(glRenderMode(GL_RENDER) == 15 && fed[4] == 0 && fed[6] == 1 && fed[11] == 0 && fed[13] == 1); glShadeModel(GL_SMOOTH);
    glFeedbackBuffer(8, GL_2D, fed); glRenderMode(GL_FEEDBACK); glPassThrough(3); EXPECT(glRenderMode(GL_FEEDBACK) == 2); glBegin(GL_POINTS); glVertex2f(0, 0); glEnd(); EXPECT(glRenderMode(GL_RENDER) == 3 && fed[0] == GL_POINT_TOKEN && fed[1] == SIZE / 2);
    PIXEL(16, 16, 0, 255, 0);
    // An indexed draw from buffers, with a base vertex and a restart, in instances; and a program current.
    static const float place[5][2] = {{9, 9}, {-0.5f, -0.5f}, {0.5f, -0.5f}, {0, 0.5f}, {0, -1}};
    static const unsigned short order[7] = {0, 1, 2, 0xffff, 2, 1, 3};
    GLuint b[2]; GL(GenBuffers)(2, b);
    GL(BindBuffer)(GL_ARRAY_BUFFER, b[0]); GL(BufferData)(GL_ARRAY_BUFFER, sizeof place, place, GL_STATIC_DRAW);
    GL(BindBuffer)(GL_ELEMENT_ARRAY_BUFFER, b[1]); GL(BufferData)(GL_ELEMENT_ARRAY_BUFFER, sizeof order, order, GL_STATIC_DRAW);
    glVertexPointer(2, GL_FLOAT, 0, NULL); glEnableClientState(GL_VERTEX_ARRAY);
    glEnable(0x8F9D /* GL_PRIMITIVE_RESTART */); CALL(void, PrimitiveRestartIndex, GLuint)(0xffff);
    glFeedbackBuffer(64, GL_2D, fed); glRenderMode(GL_FEEDBACK);
    CALL(void, DrawElementsInstancedBaseVertex, GLenum, GLsizei, GLenum, const void *, GLsizei, GLint)(GL_TRIANGLES, 7, GL_UNSIGNED_SHORT, NULL, 2, 1);
    EXPECT(glRenderMode(GL_RENDER) == 32 && fed[8] == GL_POLYGON_TOKEN && fed[10] == SIZE / 2 && fed[11] == 0 && fed[12] == SIZE / 2 && fed[13] == SIZE * 0.75f && fed[16] == GL_POLYGON_TOKEN && fed[20] == SIZE / 4);
    glDisable(0x8F9D); glDisableClientState(GL_VERTEX_ARRAY);
    NO_ERROR();
    glColor3f(1, 0, 0); glRectf(-1, -1, 1, 1); PIXEL(16, 16, 255, 0, 0);
    drop(c);
}

// Evaluators: what they start as, errors, what is read back, and current values as they were.
static void test_evaluators(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c); target();
    GLfloat f[32]; GLint i[4]; GLdouble d[32];
    static const float line[2][3] = {{-1, 0, 0}, {1, 0, 0}};
    static const float patch[2][3][4] = {{{0, 1, 2, 3}, {4, 5, 6, 7}, {8, 9, 10, 11}}, {{12, 13, 14, 15}, {16, 17, 18, 19}, {20, 21, 22, 23}}};
    glGetIntegerv(GL_MAX_EVAL_ORDER, i); EXPECT(i[0] >= 8);
    const int most = i[0];
    glGetMapfv(GL_MAP1_COLOR_4, GL_COEFF, f); EXPECT(f[0] == 1 && f[3] == 1);
    glGetMapfv(GL_MAP2_NORMAL, GL_COEFF, f); EXPECT(f[0] == 0 && f[2] == 1);
    glGetMapdv(GL_MAP2_VERTEX_4, GL_COEFF, d); EXPECT(d[0] == 0 && d[3] == 1);
    glGetMapiv(GL_MAP2_VERTEX_3, GL_ORDER, i); EXPECT(i[0] == 1 && i[1] == 1);
    glGetMapfv(GL_MAP2_VERTEX_3, GL_DOMAIN, f); EXPECT(f[0] == 0 && f[1] == 1 && f[2] == 0 && f[3] == 1);
    EXPECT(!glIsEnabled(GL_MAP1_VERTEX_3) && !glIsEnabled(GL_AUTO_NORMAL));
    NO_ERROR();
    glMap1f(GL_MAP2_VERTEX_3, 0, 1, 3, 2, &line[0][0]); ERROR_IS(GL_INVALID_ENUM);
    glMap1f(GL_MAP1_VERTEX_3, 1, 1, 3, 2, &line[0][0]); ERROR_IS(GL_INVALID_VALUE);
    glMap1f(GL_MAP1_VERTEX_3, 0, 1, 2, 2, &line[0][0]); ERROR_IS(GL_INVALID_VALUE);
    glMap1f(GL_MAP1_VERTEX_3, 0, 1, 3, 0, &line[0][0]); ERROR_IS(GL_INVALID_VALUE);
    glMap1f(GL_MAP1_VERTEX_3, 0, 1, 3, most + 1, &line[0][0]); ERROR_IS(GL_INVALID_VALUE);
    GL(ActiveTexture)(GL_TEXTURE1); glMap1f(GL_MAP1_VERTEX_3, 0, 1, 3, 2, &line[0][0]); ERROR_IS(GL_INVALID_OPERATION); GL(ActiveTexture)(GL_TEXTURE0);
    glMapGrid1f(0, 0, 1); ERROR_IS(GL_INVALID_VALUE); glMapGrid2f(1, 0, 1, 0, 0, 1); ERROR_IS(GL_INVALID_VALUE);
    glEvalMesh1(GL_FILL, 0, 1); ERROR_IS(GL_INVALID_ENUM); glEvalMesh2(GL_QUADS, 0, 1, 0, 1); ERROR_IS(GL_INVALID_ENUM);
    glGetMapfv(GL_MAP1_VERTEX_3, GL_FLAT, f); ERROR_IS(GL_INVALID_ENUM);
    glMap2f(GL_MAP2_VERTEX_4, -1, 1, 12, 2, 2, 4, 4, 3, &patch[0][0][0]); NO_ERROR();
    glGetMapfv(GL_MAP2_VERTEX_4, GL_COEFF, f); for (int k = 0; k < 24; k++) EXPECT(f[k] == k);
    glGetMapiv(GL_MAP2_VERTEX_4, GL_ORDER, i); EXPECT(i[0] == 2 && i[1] == 3);
    CALL(void, GetnMapfv, GLenum, GLenum, GLsizei, GLfloat *)(GL_MAP2_VERTEX_4, GL_COEFF, 95, f); ERROR_IS(GL_INVALID_OPERATION);
    CALL(void, GetnMapfv, GLenum, GLenum, GLsizei, GLfloat *)(GL_MAP2_VERTEX_4, GL_COEFF, 96, f); NO_ERROR();
    // A rational surface's normal is that of q = p / w; the value was worked out apart.
    float hill[4][4][4];
    for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) {
        const float w = 1 + 0.5f * (float)((a + b) % 2), z = (a == 1 || a == 2) && (b == 1 || b == 2) ? 2 : a == 3 ? -1 : 0;
        hill[a][b][0] = ((float)a - 1.5f) * w; hill[a][b][1] = ((float)b - 1.5f) * w; hill[a][b][2] = z * w; hill[a][b][3] = w;
    }
    glMap2f(GL_MAP2_VERTEX_4, 0, 1, 16, 4, 0, 1, 4, 4, &hill[0][0][0]); glEnable(GL_MAP2_VERTEX_4); glEnable(GL_AUTO_NORMAL);
    static const GLenum axes[3] = {GL_S, GL_T, GL_R}, gens[3] = {GL_TEXTURE_GEN_S, GL_TEXTURE_GEN_T, GL_TEXTURE_GEN_R};
    for (int k = 0; k < 3; k++) { glTexGeni(axes[k], GL_TEXTURE_GEN_MODE, GL_NORMAL_MAP); glEnable(gens[k]); }
    glScalef(0.25f, 0.25f, 0.25f); glEnable(GL_NORMALIZE);
    glFeedbackBuffer(32, GL_3D_COLOR_TEXTURE, f); glRenderMode(GL_FEEDBACK); glBegin(GL_POINTS); glEvalCoord2f(10.0f / 12, 0.2f); glEnd(); EXPECT(glRenderMode(GL_RENDER) == 12);
    NEAR(f[8], 0.7643); NEAR(f[9], -0.2861); NEAR(f[10], 0.5779);
    for (int k = 0; k < 3; k++) glDisable(gens[k]);
    glLoadIdentity(); glDisable(GL_MAP2_VERTEX_4); glDisable(GL_AUTO_NORMAL); glDisable(GL_NORMALIZE);
    // Without a map of vertices nothing; with one, the current color as it was, in a list whose points went as they were given.
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    float moved[2][3] = {{-1, 0.03f, 0}, {1, 0.03f, 0}}; static const float red[4] = {1, 0, 0, 1};
    glNewList(1, GL_COMPILE);
    glMap1f(GL_MAP1_VERTEX_3, 0, 1, 3, 2, &moved[0][0]); glMap1f(GL_MAP1_COLOR_4, 0, 1, 4, 1, red); glEnable(GL_MAP1_COLOR_4); glMapGrid1f(1, 0, 1);
    glBegin(GL_LINES); glEvalPoint1(0); glEvalCoord1fv((const GLfloat[1]){1}); glEnd();
    glEndList();
    memset(moved, 0, sizeof moved);
    glColor3f(0, 0, 1);
    glCallList(1); PIXEL(16, 16, 0, 0, 0);
    glEnable(GL_MAP1_VERTEX_3); glCallList(1); PIXEL(16, 16, 255, 0, 0);
    glGetFloatv(GL_CURRENT_COLOR, f); EXPECT(f[0] == 0 && f[2] == 1);
    glRectf(-1, -1, 1, 1); PIXEL(16, 16, 0, 0, 255);
    NO_ERROR();
    drop(c);
}

// The accumulation buffer: each operation's arithmetic, through the scissor and the color mask, and what has none.
static void test_accumulation(void) {
    // Of 8 bits a color.
    const EGLConfig held = config; EGLint count = 0;
    const EGLint wanted[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    EGLContext c = context(0, 0, 0, 0);
    current(c); target();
    GLint bits = 0; GLfloat f[4];
    glAccum(GL_LOAD, 1); ERROR_IS(GL_INVALID_OPERATION);
    glGetIntegerv(GL_ACCUM_RED_BITS, &bits); EXPECT(bits == 0);
    const EGLint size[] = {EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE}, other[] = {EGL_WIDTH, 2 * SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size), wide = eglCreatePbufferSurface(display, config, other);
    EXPECT(eglMakeCurrent(display, surface, surface, c));
    GL(BindFramebuffer)(GL_FRAMEBUFFER, 0); glViewport(0, 0, SIZE, SIZE);
    glGetIntegerv(GL_ACCUM_RED_BITS, &bits); EXPECT(bits == 16);
    glAccum(GL_FLAT, 1); ERROR_IS(GL_INVALID_ENUM);
    glClearAccum(2, 0.5f, -2, 0); glGetFloatv(GL_ACCUM_CLEAR_VALUE, f); EXPECT(f[0] == 1 && f[1] == 0.5f && f[2] == -1); glClearAccum(0, 0, 0, 0);
#define FILL(r, g, b) do { glClearColor(r, g, b, 1); glClear(GL_COLOR_BUFFER_BIT); } while (0)
    // Never cleared: zeros.
    FILL(1, 1, 1); glAccum(GL_RETURN, 1); PIXEL(3, 3, 0, 0, 0);
    FILL(1, 0, 0); glAccum(GL_LOAD, 0.5f); FILL(0, 1, 0); glAccum(GL_ACCUM, 0.25f); FILL(0, 0, 1); glAccum(GL_ACCUM, 0.25f);
    glAccum(GL_RETURN, 1); PIXEL(3, 3, 128, 64, 64);
    glAccum(GL_MULT, 0.5f); glAccum(GL_RETURN, 1); PIXEL(3, 3, 64, 32, 32);
    glAccum(GL_ADD, 0.25f); glAccum(GL_RETURN, 1); PIXEL(3, 3, 128, 96, 96);
    glAccum(GL_ADD, -0.5f); glAccum(GL_RETURN, 1); PIXEL(3, 3, 0, 0, 0);
    glAccum(GL_RETURN, -1); PIXEL(3, 3, 0, 32, 32);
    // Each of what the scissor and mask let through.
    glClearAccum(1, 1, 1, 1); glClear(GL_ACCUM_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 8, 8); glAccum(GL_MULT, 0.5f); glDisable(GL_SCISSOR_TEST);
    FILL(0, 0, 0); glColorMask(1, 0, 1, 1); glAccum(GL_RETURN, 1); glColorMask(1, 1, 1, 1);
    PIXEL(7, 7, 128, 0, 128); PIXEL(8, 7, 255, 0, 255);
    FILL(0.2f, 0.4f, 0.6f); glEnable(GL_SCISSOR_TEST); glScissor(8, 8, 8, 8); glAccum(GL_LOAD, 1); glDisable(GL_SCISSOR_TEST); FILL(0, 0, 0); glAccum(GL_RETURN, 1); PIXEL(9, 9, 51, 102, 153); PIXEL(17, 9, 255, 255, 255);
    // State around it is as it was: a blended, textured draw goes on; scenes add up as motion blur has them.
    glClearAccum(0, 0, 0, 0);
    glClear(GL_ACCUM_BUFFER_BIT | GL_COLOR_BUFFER_BIT); glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE);
    for (int k = 0; k < 4; k++) {
        glClear(GL_COLOR_BUFFER_BIT); glColor3f(0.5f, 0, 0); glRectf(-1, -1, 1, 1); glColor3f(0.25f, 1, 0); glRectf(-1 + 0.5f * k, -1, -0.5f + 0.5f * k, 1);
        glAccum(k ? GL_ACCUM : GL_LOAD, 0.25f);
    }
    glAccum(GL_RETURN, 1); PIXEL(4, 4, 143, 64, 0); PIXEL(28, 4, 143, 64, 0);
    glDisable(GL_BLEND);
    // Nothing of it while selecting; in a list; the stack's clear value; another surface's starts at zeros.
    GLuint names[4]; glSelectBuffer(4, names); glRenderMode(GL_SELECT); glAccum(GL_ADD, 1); glClear(GL_ACCUM_BUFFER_BIT | GL_COLOR_BUFFER_BIT); glRenderMode(GL_RENDER); PIXEL(4, 4, 143, 64, 0);
    glNewList(1, GL_COMPILE); glAccum(GL_MULT, 2); glAccum(GL_RETURN, 1); glEndList(); glCallList(1); PIXEL(4, 4, 255, 128, 0);
    EXPECT(eglMakeCurrent(display, wide, wide, c)); glViewport(0, 0, 2 * SIZE, SIZE);
    FILL(1, 1, 1); glAccum(GL_RETURN, 1); PIXEL(40, 3, 0, 0, 0); FILL(0, 0.5f, 1); glAccum(GL_LOAD, 1); FILL(0, 0, 0); glAccum(GL_RETURN, 1); PIXEL(60, 30, 0, 128, 255);
    NO_ERROR();
    drop(c);
    eglDestroySurface(display, surface); eglDestroySurface(display, wide);
    config = held;
}

// Assembly programs: their objects, parameters, queries and errors; what is drawn with them compat.c compares.
static int assembled(GLenum target, const char *text) {
    GLint at = -2;
    GL(ProgramStringARB)(target, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(text), text);
    glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &at);
    return at;
}

static void test_assembly(void) {
    const GLenum V = GL_VERTEX_PROGRAM_ARB, F = GL_FRAGMENT_PROGRAM_ARB;
    EGLContext c = context(0, 0, 0, 0), other = eglCreateContext(display, config, c, NULL);
    current(c);
    target();
    for (int k = 0; k < 4; k++) {
        static const char *const names[4] = {"GL_ARB_vertex_program", "GL_ARB_fragment_program", "GL_ARB_fragment_program_shadow", "GL_EXT_gpu_program_parameters"};
        EXPECT(strstr((const char *)glGetString(GL_EXTENSIONS), names[k]));
    }
    // Names: a program is made when bound, of one kind; deleting the bound one binds 0.
    GLuint p[3];
    GLint v = -1;
    GLfloat f[16];
    GLdouble d[4];
    GL(GenProgramsARB)(3, p);
    EXPECT(p[0] && p[1] && p[2] && !GL(IsProgramARB)(p[0]) && !GL(IsProgramARB)(0));
    GL(BindProgramARB)(V, p[0]); GL(BindProgramARB)(F, p[1]);
    EXPECT(GL(IsProgramARB)(p[0]));
    GL(BindProgramARB)(F, p[0]); ERROR_IS(GL_INVALID_OPERATION);
    GL(BindProgramARB)(GL_TEXTURE_2D, p[0]); ERROR_IS(GL_INVALID_ENUM);
    GL(GetProgramivARB)(F, GL_PROGRAM_BINDING_ARB, &v); EXPECT(v == (GLint)p[1]);
    GL(GenProgramsARB)(-1, p); ERROR_IS(GL_INVALID_VALUE);
    GL(BindProgramARB)(V, 777); EXPECT(GL(IsProgramARB)(777)); v = 777; GL(DeleteProgramsARB)(1, (GLuint *)&v);
    GL(GetProgramivARB)(V, GL_PROGRAM_BINDING_ARB, &v); EXPECT(v == 0 && !GL(IsProgramARB)(777));
    // Loading: errors say where, and leave the program there was.
    static const char *red = "!!ARBfp1.0\nMOV result.color, {1, 0, 0, 1};\nEND", *local = "!!ARBfp1.0\nTEMP t;\nMOV t, program.local[3];\nTEX t.a, t, texture[0], 2D;\nMOV result.color, t;\nEND\n";
    GL(BindProgramARB)(V, p[0]);
    EXPECT(assembled(F, red) == -1 && !strlen((const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB)));
    EXPECT(assembled(F, "!!ARBfp1.0\nMOV result.color, nothing;\nEND\n") == 29); ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(strlen((const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB)));
    EXPECT(assembled(F, "!!ARBvp1.0\nEND\n") == 0); ERROR_IS(GL_INVALID_OPERATION);
    EXPECT(assembled(F, "") == 0); ERROR_IS(GL_INVALID_OPERATION);
    GL(ProgramStringARB)(F, GL_TEXTURE_2D, 1, "x"); ERROR_IS(GL_INVALID_ENUM);
    char text[200] = {0};
    GL(GetProgramivARB)(F, GL_PROGRAM_LENGTH_ARB, &v); EXPECT(v == (GLint)strlen(red));
    GL(GetProgramStringARB)(F, GL_PROGRAM_STRING_ARB, text); EXPECT(!strcmp(text, red));
    EXPECT(assembled(F, local) == -1);
    GL(GetProgramivARB)(F, GL_PROGRAM_INSTRUCTIONS_ARB, &v); EXPECT(v == 3);
    GL(GetProgramivARB)(F, GL_PROGRAM_TEX_INSTRUCTIONS_ARB, &v); EXPECT(v == 1);
    GL(GetProgramivARB)(F, GL_PROGRAM_ALU_INSTRUCTIONS_ARB, &v); EXPECT(v == 2);
    GL(GetProgramivARB)(F, GL_PROGRAM_TEX_INDIRECTIONS_ARB, &v); EXPECT(v == 2);
    GL(GetProgramivARB)(F, GL_PROGRAM_TEMPORARIES_ARB, &v); EXPECT(v == 1);
    GL(GetProgramivARB)(F, GL_PROGRAM_PARAMETERS_ARB, &v); EXPECT(v == 1);
    GL(GetProgramivARB)(F, GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB, &v); EXPECT(v == 1);
    NO_ERROR();
    GL(GetProgramivARB)(F, GL_PROGRAM_ADDRESS_REGISTERS_ARB, &v); ERROR_IS(GL_INVALID_ENUM);
    GL(GetProgramivARB)(V, GL_PROGRAM_TEX_INSTRUCTIONS_ARB, &v); ERROR_IS(GL_INVALID_ENUM);
    GL(GetProgramivARB)(V, GL_MAX_PROGRAM_ENV_PARAMETERS_ARB, &v); EXPECT(v >= 96);
    // Parameters, set and read in either precision; several at once.
    static const GLfloat rows[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    GL(ProgramEnvParameter4dARB)(V, 5, 0.5, 1, 2, 3); GL(GetProgramEnvParameterfvARB)(V, 5, f); EXPECT(f[0] == 0.5f && f[3] == 3);
    GL(GetProgramEnvParameterfvARB)(F, 5, f); EXPECT(f[0] == 0 && f[3] == 0);
    CALL(void, ProgramLocalParameters4fvEXT, GLenum, GLuint, GLsizei, const GLfloat *)(V, v - 2, 2, rows);
    GL(GetProgramLocalParameterdvARB)(V, v - 1, d); EXPECT(d[0] == 5 && d[3] == 8);
    NO_ERROR();
    CALL(void, ProgramEnvParameters4fvEXT, GLenum, GLuint, GLsizei, const GLfloat *)(V, v - 1, 2, rows); ERROR_IS(GL_INVALID_VALUE);
    GL(ProgramLocalParameter4fvARB)(V, v, rows); ERROR_IS(GL_INVALID_VALUE);
    GL(GetProgramEnvParameterdvARB)(F, v, d); ERROR_IS(GL_INVALID_VALUE);
    // Program matrices.
    glMatrixMode(GL_MATRIX0_ARB + 1); glLoadIdentity(); glTranslatef(1, 2, 3); glPushMatrix();
    glGetIntegerv(GL_CURRENT_MATRIX_STACK_DEPTH_ARB, &v); EXPECT(v == 2);
    glGetFloatv(GL_TRANSPOSE_CURRENT_MATRIX_ARB, f); EXPECT(f[3] == 1 && f[7] == 2 && f[11] == 3);
    glPopMatrix(); glPopMatrix(); ERROR_IS(GL_STACK_UNDERFLOW);
    glGetIntegerv(GL_MAX_PROGRAM_MATRICES_ARB, &v); glMatrixMode(GL_MATRIX0_ARB + v); ERROR_IS(GL_INVALID_ENUM);
    glMatrixMode(GL_MODELVIEW);
    // Draws: without a program loaded an error; new parameters and texts in the next draw; a program object is used before them.
    glEnable(V); EXPECT(glIsEnabled(V));
    glRectf(-1, -1, 1, 1); ERROR_IS(GL_INVALID_OPERATION);
    glDisable(V); glEnable(F);
    unsigned char white[4] = {255, 255, 255, 255};
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    glRectf(-1, -1, 1, 1); PIXEL(4, 4, 0, 0, 0);
    GL(ProgramLocalParameter4fARB)(F, 3, 0, 1, 0, 1); glRectf(-1, -1, 1, 1); PIXEL(4, 4, 0, 255, 0);
    GL(ProgramLocalParameter4fARB)(F, 3, 0, 1, 1, 1); glRectf(-1, -1, 1, 1); PIXEL(4, 4, 0, 255, 255);
    EXPECT(assembled(F, red) == -1); glRectf(-1, -1, 1, 1); PIXEL(4, 4, 255, 0, 0);
    GLuint g = GL(CreateProgram)();
    GL(AttachShader)(g, shader(GL_FRAGMENT_SHADER, "void main() { gl_FragColor = vec4(0.0, 0.0, 1.0, 1.0); }\n"));
    EXPECT(link(g)); GL(UseProgram)(g); glRectf(-1, -1, 1, 1); PIXEL(4, 4, 0, 0, 255);
    // Its missing stage is the vertex program.
    EXPECT(assembled(V, "!!ARBvp1.0\nMUL result.position, vertex.position, {0.5, 0.5, 1, 1};\nEND\n") == -1);
    glClear(GL_COLOR_BUFFER_BIT); glEnable(V); glRectf(-1, -1, 1, 1); PIXEL(4, 4, 0, 0, 0); PIXEL(16, 16, 0, 0, 255);
    GL(UseProgram)(0); glDisable(F); glColor3f(1, 1, 0);
    EXPECT(assembled(V, "!!ARBvp1.0\nMOV result.position, vertex.position;\nMOV result.color, vertex.color;\nEND\n") == -1);
    glRectf(-1, -1, 1, 1); PIXEL(4, 4, 255, 255, 0);
    // The attribute stack, and lists.
    glPushAttrib(GL_ENABLE_BIT); glDisable(V); glEnable(F); glPopAttrib(); EXPECT(glIsEnabled(V) && !glIsEnabled(F));
    glNewList(1, GL_COMPILE); GL(BindProgramARB)(F, p[2]); GL(ProgramStringARB)(F, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(local), local);
    GL(ProgramLocalParameter4fARB)(F, 3, 1, 0, 1, 1); glEnable(F); glRectf(-1, -1, 1, 1); glEndList();
    GL(GetProgramivARB)(F, GL_PROGRAM_BINDING_ARB, &v); EXPECT(v == (GLint)p[1]);
    glCallList(1); PIXEL(4, 4, 255, 0, 255);
    // The default program; pixels drawn through a fragment program.
    GL(BindProgramARB)(F, 0); EXPECT(assembled(F, "!!ARBfp1.0\nMOV result.color, fragment.color.gbra;\nEND\n") == -1);
    glRectf(-1, -1, 1, 1); PIXEL(4, 4, 255, 0, 255);
    glDisable(V); unsigned char some[4] = {10, 20, 30, 255}; glRasterPos2f(-1, -1); glPixelZoom(8, 8); glDrawPixels(1, 1, GL_RGBA, GL_UNSIGNED_BYTE, some); PIXEL(4, 4, 20, 30, 10); PIXEL(12, 4, 255, 0, 255);
    NO_ERROR();
    // Programs are the share group's, parameters of program.env and what is bound the context's.
    glFinish();
    current(other);
    target();
    EXPECT(GL(IsProgramARB)(p[1]));
    GL(BindProgramARB)(F, p[2]); glEnable(F); glRectf(-1, -1, 1, 1); PIXEL(4, 4, 255, 0, 255);
    GL(GetProgramLocalParameterfvARB)(F, 3, f); EXPECT(f[0] == 1 && f[2] == 1);
    GL(GetProgramEnvParameterfvARB)(V, 5, f); EXPECT(f[0] == 0);
    current(c);
    GL(DeleteProgramsARB)(3, p); EXPECT(!GL(IsProgramARB)(p[2]));
    current(other);
    glClear(GL_COLOR_BUFFER_BIT); glRectf(-1, -1, 1, 1); PIXEL(4, 4, 255, 0, 255);
    NO_ERROR();
    drop(c);
    current(other);
    drop(other);
}

// The commands only their state is left of, the texture parameters of the profile read back, and attachments of another kind than
// what is written to them.
static void test_leftovers(void) {
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    GLint v = 0;
    GLfloat f = 0;
    glGetIntegerv(GL_INDEX_WRITEMASK, &v); EXPECT(v == -1);
    glPushAttrib(GL_COLOR_BUFFER_BIT);
    glClearIndex(3.5f); glIndexMask(0x55);
    glGetFloatv(GL_INDEX_CLEAR_VALUE, &f); NEAR(f, 3.5f);
    glGetIntegerv(GL_INDEX_WRITEMASK, &v); EXPECT(v == 0x55);
    glPopAttrib();
    glGetFloatv(GL_INDEX_CLEAR_VALUE, &f); NEAR(f, 0);
    glGetIntegerv(GL_INDEX_WRITEMASK, &v); EXPECT(v == -1);
    GLuint t[3];
    glGenTextures(3, t);
    glBindTexture(GL_TEXTURE_2D, t[1]); glBindTexture(GL_TEXTURE_2D, t[0]);
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_PRIORITY, &f); NEAR(f, 1);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_RESIDENT, &v); EXPECT(v == 1);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, &v); EXPECT(v == 0);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, &v); EXPECT(v == GL_LUMINANCE);
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE); glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_ALPHA);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, &v); EXPECT(v == 1);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, &v); EXPECT(v == GL_ALPHA);
    NO_ERROR();
    const GLclampf wanted[3] = {0.25f, 2, 0.5f};
    glPushAttrib(GL_TEXTURE_BIT);
    glPrioritizeTextures(3, t, wanted); NO_ERROR();
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_PRIORITY, &f); NEAR(f, 0.25);
    glPopAttrib();
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_PRIORITY, &f); NEAR(f, 1);
    glNewList(1, GL_COMPILE);
    glPrioritizeTextures(3, t, wanted);
    EXPECT(glAreTexturesResident(2, t, NULL));    // executed at once
    glClearIndex(2);
    glEndList();
    NO_ERROR();
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_PRIORITY, &f); NEAR(f, 1);
    glCallList(1);
    glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_PRIORITY, &f); NEAR(f, 0.25);
    glGetFloatv(GL_INDEX_CLEAR_VALUE, &f); NEAR(f, 2);
    glPrioritizeTextures(-1, t, wanted); ERROR_IS(GL_INVALID_VALUE);
    GLboolean r[3] = {7, 7, 7};
    EXPECT(glAreTexturesResident(2, t, r)); NO_ERROR();
    EXPECT(r[0] == 7 && r[1] == 7);
    EXPECT(!glAreTexturesResident(3, t, r)); ERROR_IS(GL_INVALID_VALUE);    // never bound: no texture yet
    EXPECT(!glAreTexturesResident(-1, t, r)); ERROR_IS(GL_INVALID_VALUE);
    GLubyte rows[128];
    CALL(void, GetnPolygonStipple, GLsizei, GLubyte *)(127, rows); ERROR_IS(GL_INVALID_OPERATION);
    CALL(void, GetnPolygonStipple, GLsizei, GLubyte *)(128, rows); NO_ERROR();
    EXPECT(rows[0] == 0xff && rows[127] == 0xff);
    CALL(void, GetnMinmax, GLenum, GLboolean, GLenum, GLenum, GLsizei, void *)(0x802E, 0, GL_RGBA, GL_FLOAT, 32, rows); ERROR_IS(GL_INVALID_ENUM);
    glDeleteTextures(3, t);
    // Colors of one kind drawn to attachments of another: undefined there, no error, and the depth as it should be. (Host Vulkan
    // allows the same, but MoltenVK, which these tests run it on, makes no such pipeline.)
    const char *on = getenv("TEZHIP_GL_TARGET");
    if (on && !strcmp(on, "vulkan")) { drop(c); return; }
    static const char *vs = "#version 330\nvoid main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0.0, 1.0); }";
    static const struct { GLenum format, given; const char *text; } kinds[4] = {
        {0x8D82 /* GL_RGBA32I */, 0x8D99, "#version 330\nout vec4 color;\nvoid main() { color = vec4(1.0); }"},
        {GL_RGBA8, GL_RGBA, "#version 330\nout uvec4 color;\nvoid main() { color = uvec4(1u); }"},
        {0x8D7C /* GL_RGBA8UI */, 0x8D99, "#version 330\nout ivec4 color;\nvoid main() { color = ivec4(1); }"},
        {0x8D82, 0x8D99, NULL}};
    GLuint vao, fb;
    CALL(void, GenVertexArrays, GLsizei, GLuint *)(1, &vao); CALL(void, BindVertexArray, GLuint)(vao);
    for (int k = 0; k < 4; k++) {
        GLuint p = GL(CreateProgram)(), made[2];
        GL(AttachShader)(p, shader(GL_VERTEX_SHADER, vs));
        if (kinds[k].text) GL(AttachShader)(p, shader(GL_FRAGMENT_SHADER, kinds[k].text));
        EXPECT(link(p));
        GL(UseProgram)(p);
        glGenTextures(2, made);
        glBindTexture(GL_TEXTURE_2D, made[0]);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)kinds[k].format, SIZE, SIZE, 0, kinds[k].given, kinds[k].given == GL_RGBA ? GL_UNSIGNED_BYTE : k == 2 ? GL_UNSIGNED_BYTE : GL_INT, NULL);
        glBindTexture(GL_TEXTURE_2D, made[1]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, SIZE, SIZE, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
        GL(GenFramebuffers)(1, &fb); GL(BindFramebuffer)(GL_FRAMEBUFFER, fb);
        GL(FramebufferTexture2D)(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, made[0], 0);
        GL(FramebufferTexture2D)(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, made[1], 0);
        EXPECT(GL(CheckFramebufferStatus)(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        NO_ERROR();
        glDrawArrays(GL_TRIANGLES, 0, 3);
        NO_ERROR();
        GLfloat depth = 0;
        glReadPixels(SIZE / 4, SIZE / 4, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
        NEAR(depth, 0.5);
        glDisable(GL_DEPTH_TEST);
    }
    NO_ERROR();
    drop(c);
}

// The extensions old programs ask for: listed by their names, their commands there under the names they gave them, and working.
static void test_old_extensions(void) {
    static const char *const names[] = {
        "GL_ARB_vertex_buffer_object", "glBindBufferARB", "GL_ARB_shader_objects", "glCreateProgramObjectARB", "GL_ARB_multitexture", "glMultiTexCoord2fARB", "GL_ARB_occlusion_query", "glBeginQueryARB",
        "GL_EXT_framebuffer_object", "glGenFramebuffersEXT", "GL_EXT_framebuffer_blit", "glBlitFramebufferEXT", "GL_ARB_texture_compression", "glCompressedTexImage2DARB", "GL_EXT_blend_color", "glBlendColorEXT",
        "GL_EXT_blend_minmax", "glBlendEquationEXT", "GL_EXT_point_parameters", "glPointParameterfEXT", "GL_EXT_compiled_vertex_array", "glLockArraysEXT", "GL_APPLE_vertex_array_object", "glBindVertexArrayAPPLE",
        "GL_EXT_texture_compression_s3tc", NULL, "GL_ARB_texture_float", NULL, "GL_EXT_texture_sRGB", NULL, "GL_EXT_abgr", NULL};
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    target();
    const char *listed = (const char *)glGetString(GL_EXTENSIONS);
    for (unsigned k = 0; k < sizeof names / sizeof *names; k += 2) {
        const char *at = strstr(listed, names[k]);
        const size_t n = strlen(names[k]);
        if (!at || (at[n] != ' ' && at[n] != 0) || (names[k + 1] && !eglGetProcAddress(names[k + 1]))) { fprintf(stderr, "%s or %s is missing\n", names[k], names[k + 1] ? names[k + 1] : "-"); exit(1); }
    }
    // Names never generated, which these take.
    GL(BindFramebufferEXT)(GL_FRAMEBUFFER_EXT, 77); EXPECT(GL(IsFramebufferEXT)(77));
    GL(BindRenderbufferEXT)(GL_RENDERBUFFER_EXT, 78); EXPECT(GL(IsRenderbufferEXT)(78));
    GL(BindFramebufferEXT)(GL_FRAMEBUFFER_EXT, 0); GL(BindRenderbufferEXT)(GL_RENDERBUFFER_EXT, 0);
    target();
    // One query and one deletion for shaders and programs both.
    GLhandleARB s = GL(CreateShaderObjectARB)(GL_FRAGMENT_SHADER_ARB), p = GL(CreateProgramObjectARB)();
    const GLcharARB *text = "void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }";
    GLint v = 0;
    GL(ShaderSourceARB)(s, 1, &text, NULL); GL(CompileShaderARB)(s); GL(AttachObjectARB)(p, s); GL(LinkProgramARB)(p);
    GL(GetObjectParameterivARB)(s, GL_OBJECT_COMPILE_STATUS_ARB, &v); EXPECT(v == 1);
    GL(GetObjectParameterivARB)(p, GL_OBJECT_LINK_STATUS_ARB, &v); EXPECT(v == 1);
    GL(GetObjectParameterivARB)(p, GL_OBJECT_TYPE_ARB, &v); EXPECT(v == GL_PROGRAM_OBJECT_ARB);
    GL(UseProgramObjectARB)(p); EXPECT(GL(GetHandleARB)(GL_PROGRAM_OBJECT_ARB) == p); GL(UseProgramObjectARB)(0);
    GL(DeleteObjectARB)(s); GL(DeleteObjectARB)(p); EXPECT(!GL(IsProgram)((GLuint)(uintptr_t)p) && !GL(IsShader)((GLuint)(uintptr_t)s));
    NO_ERROR();
    CALL(void, LockArraysEXT, GLint, GLsizei)(2, 5); glGetIntegerv(0x81A9 /* GL_ARRAY_ELEMENT_LOCK_COUNT_EXT */, &v); EXPECT(v == 5);
    CALL(void, LockArraysEXT, GLint, GLsizei)(0, 5); ERROR_IS(GL_INVALID_OPERATION);
    CALL(void, UnlockArraysEXT, void)(); glGetIntegerv(0x81A9 /* GL_ARRAY_ELEMENT_LOCK_COUNT_EXT */, &v); EXPECT(v == 0);
    CALL(void, UnlockArraysEXT, void)(); ERROR_IS(GL_INVALID_OPERATION);
    // S3TC: the blocks given come back, as colors too; a size that is not theirs is refused.
    static const unsigned char block[8] = {0x00, 0xF8, 0x1F, 0x00, 0xE4, 0xE4, 0xE4, 0xE4};    // red, blue and the two between, in columns
    unsigned char back[64];
    GLuint t;
    glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
    GL(CompressedTexImage2D)(GL_TEXTURE_2D, 0, GL_COMPRESSED_RGB_S3TC_DXT1_EXT, 4, 4, 0, 8, block);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED, &v); EXPECT(v == 1);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_COMPRESSED_IMAGE_SIZE, &v); EXPECT(v == 8);
    GL(GetCompressedTexImage)(GL_TEXTURE_2D, 0, back); EXPECT(!memcmp(back, block, 8));
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, back);
    static const unsigned char row[16] = {255, 0, 0, 255, 0, 0, 255, 255, 170, 0, 85, 255, 85, 0, 170, 255};
    for (int k = 0; k < 64; k++) EXPECT(abs(back[k] - row[k % 16]) <= 1);
    NO_ERROR();
    GL(CompressedTexImage2D)(GL_TEXTURE_2D, 0, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT, 4, 4, 0, 8, block); ERROR_IS(GL_INVALID_VALUE);
    GL(CompressedTexSubImage2D)(GL_TEXTURE_2D, 0, 1, 0, 4, 4, GL_COMPRESSED_RGB_S3TC_DXT1_EXT, 8, block); EXPECT(glGetError());
    glDeleteTextures(1, &t);
    // A shadow map as old programs make it: the depth of a target with stencil too, copied to a texture with none.
    GLuint fb, both, color, depth;
    glGenTextures(1, &color); glBindTexture(GL_TEXTURE_2D, color); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIZE, SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    GL(GenRenderbuffersEXT)(1, &both); GL(BindRenderbufferEXT)(GL_RENDERBUFFER_EXT, both); GL(RenderbufferStorageEXT)(GL_RENDERBUFFER_EXT, GL_DEPTH24_STENCIL8_EXT, SIZE, SIZE);
    GL(GenFramebuffersEXT)(1, &fb); GL(BindFramebufferEXT)(GL_FRAMEBUFFER_EXT, fb);
    GL(FramebufferTexture2DEXT)(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, color, 0);
    GL(FramebufferRenderbufferEXT)(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, both);
    GL(FramebufferRenderbufferEXT)(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, both);
    EXPECT(GL(CheckFramebufferStatusEXT)(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT);
    glClearDepth(0.75); glClear(GL_DEPTH_BUFFER_BIT); glClearDepth(1);
    glEnable(GL_SCISSOR_TEST); glScissor(4, 6, 8, 8); glClearDepth(0.25); glClear(GL_DEPTH_BUFFER_BIT); glDisable(GL_SCISSOR_TEST); glClearDepth(1);
    glGenTextures(1, &depth); glBindTexture(GL_TEXTURE_2D, depth);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, 0, 0, SIZE, SIZE, 0);
    NO_ERROR();
    static GLfloat depths[SIZE * SIZE];
    glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    for (int y = 0; y < SIZE; y++) for (int x = 0; x < SIZE; x++) NEAR(depths[y * SIZE + x], x >= 4 && x < 12 && y >= 6 && y < 14 ? 0.25 : 0.75);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 20, 10, 4, 6, 8, 8);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    NEAR(depths[10 * SIZE + 20], 0.25); NEAR(depths[17 * SIZE + 27], 0.25); NEAR(depths[18 * SIZE + 27], 0.75); NEAR(depths[10 * SIZE + 28], 0.75);
    NO_ERROR();
    target();
    // Bitmaps at whole coordinates, where the matrices' arithmetic falls just short of them: every one in windows of these sizes.
    static const int sizes[4] = {25, 27, 29, 31};
    static const GLubyte dot[4] = {0x80};
    unsigned char pixels[SIZE * SIZE * 4];
    glMatrixMode(GL_PROJECTION); glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glClearColor(0, 0, 0, 0); glColor3f(1, 1, 1);
    for (int k = 0; k < 4; k++) {
        glViewport(0, 0, sizes[k], sizes[k]);
        glLoadIdentity(); glOrtho(0, sizes[k], 0, sizes[k], -1, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        for (int x = 0; x < sizes[k]; x++) { glRasterPos2i(x, x); glBitmap(1, 1, 0, 0, 0, 0, dot); }
        glReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        for (int y = 0; y < SIZE; y++) for (int x = 0; x < SIZE; x++) EXPECT((pixels[4 * (y * SIZE + x)] == 255) == (x == y && x < sizes[k]));
    }
    NO_ERROR();
    drop(c);
}

// One block in two shaders of a stage (GLSL 4.60, 4.3.9): the same members and array size, named in both or neither, whatever the names.
static void test_shared_blocks(void) {
    static const struct { const char *first, *second; int links; } pairs[] = {
        {"buffer B { int x; }; void other(); void main() { other(); x += 2; }", "buffer B { int x; }; void other() { x += 3; }", 1},
        {"buffer B { int x; }; void other(); void main() { other(); x += 2; }", "buffer B { uint x; }; void other() { x += 3; }", 0},
        {"buffer B { int x; } b[2]; void other(); void main() { other(); b[0].x += 2; }", "buffer B { int x; } b[2]; void other() { b[1].x += 3; }", 1},
        {"buffer B { int x; } b[2]; void other(); void main() { other(); b[0].x += 2; }", "buffer B { int x; } b[3]; void other() { b[1].x += 3; }", 0},
        {"buffer B { int x; } b[2]; void other(); void main() { other(); b[0].x += 2; }", "buffer B { int x; } b; void other() { b.x += 3; }", 0},
        {"buffer B { int x; } b; void other(); void main() { other(); b.x += 2; }", "buffer B { int x; } c; void other() { c.x += 3; }", 1},
        {"buffer B { int x; } b; void other(); void main() { other(); b.x += 2; }", "buffer B { int x; }; void other() { x += 3; }", 0},
        {"uniform B { vec4 v; } b; out vec4 o; void other(); void main() { other(); o = b.v; }", "uniform B { vec4 v; } c; vec4 w; void other() { w = c.v; }", 1},
        {"uniform B { vec4 v; } b[2]; out vec4 o; void other(); void main() { other(); o = b[0].v; }", "uniform B { vec4 v; } b[3]; vec4 w; void other() { w = b[1].v; }", 0}};
    EGLContext c = context(0, 0, 0, 0);
    current(c);
    for (unsigned k = 0; k < sizeof pairs / sizeof *pairs; k++) {
        char text[2][512];
        snprintf(text[0], 512, "#version 430\n%s\n", pairs[k].first); snprintf(text[1], 512, "#version 430\n%s\n", pairs[k].second);
        GLuint p = GL(CreateProgram)();
        GL(AttachShader)(p, shader(GL_FRAGMENT_SHADER, text[0])); GL(AttachShader)(p, shader(GL_FRAGMENT_SHADER, text[1]));
        GL(LinkProgram)(p);
        GLint v = 0;
        GL(GetProgramiv)(p, GL_LINK_STATUS, &v);
        if (v != pairs[k].links) { char log[512]; GL(GetProgramInfoLog)(p, 512, NULL, log); fprintf(stderr, "block pair %u: %s\n", k, log); exit(1); }
        GL(DeleteProgram)(p);
    }
    NO_ERROR();
    drop(c);
}

int main(void) {
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    EXPECT(eglBindAPI(EGL_OPENGL_API));
    EGLint count = 0;
    const EGLint wanted[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    test_contexts();
    test_core_refuses();
    test_types();
    test_rules();
    test_draws();
    test_halves();
    test_clamped_colors();
    test_stages_apart();
    test_shared_program();
    test_lists();
    test_attributes();
    test_outlines();
    test_pixels();
    test_pixel_state();
    test_lines();
    test_render_modes();
    test_evaluators();
    test_accumulation();
    test_assembly();
    test_leftovers();
    test_old_extensions();
    test_shared_blocks();
    eglTerminate(display);
    printf("ok\n");
    return 0;
}
