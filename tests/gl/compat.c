// The compatibility profile against another implementation: each scene is drawn by Apple's OpenGL 2.1 and by
// Tezhip, through the same calls, and the pixels are compared. Differences allowed: `tolerance` steps of 255 in a component
// anywhere, and more in the few pixels a scene states (edges, where rasterization may choose another sample).
//
// Tezhip draws each scene four times: directly, from a display list, while one is compiled (GL_COMPILE_AND_EXECUTE), and after
// all its state was pushed, set otherwise and popped.
//
//   gl_compat [SCENE|all] [DIRECTORY]   one scene or all; the two images of each written as PPMs in DIRECTORY
#define GL_SILENCE_DEPRECATION
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#define SIZE 128
#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

#define COMMANDS(F) F(Begin) F(End) F(Vertex2f) F(Vertex3f) F(Vertex4f) F(Vertex3fv) F(Vertex2i) F(Vertex3d) F(Color3f) F(Color4f) F(Color3ub) F(Color4ub) F(Color4fv) F(Normal3f) \
    F(TexCoord1f) F(TexCoord2f) F(TexCoord3f) F(TexCoord4f) F(MultiTexCoord2f) F(MultiTexCoord4f) F(SecondaryColor3f) F(FogCoordf) F(EdgeFlag) F(Rectf) F(ArrayElement) \
    F(Enable) F(Disable) F(IsEnabled) F(ShadeModel) F(MatrixMode) F(LoadIdentity) F(LoadMatrixf) F(MultMatrixf) F(MultTransposeMatrixf) F(PushMatrix) F(PopMatrix) F(Translatef) F(Rotatef) \
    F(Rotated) F(Scalef) F(Ortho) F(Frustum) F(Lightfv) F(Lightf) F(LightModelfv) F(LightModeli) F(Materialfv) F(Materialf) F(ColorMaterial) F(Fogf) F(Fogi) F(Fogfv) F(AlphaFunc) \
    F(ClipPlane) F(TexEnvi) F(TexEnvf) F(TexEnvfv) F(TexGeni) F(TexGenfv) F(PointSize) F(PointParameterf) F(PointParameterfv) F(GenTextures) F(BindTexture) F(DeleteTextures) F(ActiveTexture) \
    F(TexImage1D) F(TexImage2D) F(TexImage3D) F(TexSubImage2D) F(TexParameteri) F(TexParameterf) F(PixelStorei) F(ReadPixels) F(Clear) F(ClearColor) F(Viewport) F(GetError) F(GetString) F(GetFloatv) \
    F(GetIntegerv) F(DepthFunc) F(BlendFunc) F(CullFace) F(FrontFace) F(EnableClientState) F(DisableClientState) F(ClientActiveTexture) F(VertexPointer) F(NormalPointer) F(ColorPointer) \
    F(SecondaryColorPointer) F(TexCoordPointer) F(FogCoordPointer) F(InterleavedArrays) F(DrawArrays) F(DrawElements) F(GenBuffers) F(BindBuffer) F(BufferData) F(DeleteBuffers) \
    F(GenFramebuffers) F(BindFramebuffer) F(FramebufferTexture2D) F(GenRenderbuffers) F(BindRenderbuffer) F(RenderbufferStorage) F(FramebufferRenderbuffer) F(CheckFramebufferStatus) \
    F(CreateShader) F(ShaderSource) F(CompileShader) F(GetShaderiv) F(GetShaderInfoLog) F(CreateProgram) F(AttachShader) F(LinkProgram) F(GetProgramiv) F(GetProgramInfoLog) F(UseProgram) \
    F(DeleteProgram) F(GetUniformLocation) F(Uniform1i) F(Uniform1f) F(Uniform4f) F(VertexAttrib4f) F(VertexAttrib2f) F(BindAttribLocation) F(VertexAttribPointer) F(EnableVertexAttribArray) \
    F(DisableVertexAttribArray) F(GetLightfv) F(GetMaterialfv) F(GetTexEnviv) F(GetTexGenfv) F(GetClipPlane) F(GetPointerv) F(Finish) F(LineWidth) \
    F(NewList) F(EndList) F(CallList) F(CallLists) F(ListBase) F(GenLists) F(DeleteLists) F(IsList) F(TexCoord4fv) F(MultiDrawArrays) \
    F(PushAttrib) F(PopAttrib) F(PushClientAttrib) F(PopClientAttrib) F(DepthMask) F(ColorMask) F(StencilFunc) F(StencilOp) F(StencilMask) F(ClearDepth) F(ClearStencil) \
    F(BlendColor) F(BlendEquation) F(BlendFuncSeparate) F(LogicOp) F(PolygonMode) F(PolygonOffset) F(Hint) F(SampleCoverage) F(DepthRange) F(Scissor) F(DrawBuffer) F(ReadBuffer) \
    F(GetTexParameterfv) F(Indexi) F(EdgeFlagPointer) F(TexGenf) F(GetVertexAttribfv) F(GetTexEnvfv) \
    F(RasterPos2f) F(RasterPos3f) F(RasterPos4f) F(RasterPos2i) F(RasterPos3dv) F(WindowPos2f) F(WindowPos3f) F(WindowPos2i) F(Bitmap) F(DrawPixels) F(CopyPixels) F(PixelZoom) \
    F(PixelTransferf) F(PixelTransferi) F(PixelMapfv) F(PixelMapuiv) F(PixelMapusv) F(GetPixelMapfv) \
    F(LineStipple) F(PolygonStipple) F(GetPolygonStipple) \
    F(Map1f) F(Map1d) F(Map2f) F(MapGrid1f) F(MapGrid1d) F(MapGrid2f) F(EvalCoord1f) F(EvalPoint1) F(EvalMesh1) F(EvalMesh2) F(FeedbackBuffer) F(SelectBuffer) \
    F(RenderMode) F(InitNames) F(LoadName) F(PushName) F(PopName) F(PassThrough) F(ClearAccum) \
    F(GenProgramsARB) F(BindProgramARB) F(DeleteProgramsARB) F(ProgramStringARB) F(ProgramEnvParameter4fARB) F(ProgramEnvParameter4fvARB) F(ProgramLocalParameter4fARB) \
    F(ProgramLocalParameter4fvARB) F(GetProgramivARB) \
    F(GenVertexArraysAPPLE) F(BindVertexArrayAPPLE) F(DeleteVertexArraysAPPLE) F(CompressedTexImage2D) F(CompressedTexSubImage2D) F(GetTexImage)
#define DECLARE(name) __typeof__(&gl##name) name;
static struct { COMMANDS(DECLARE) } gl;
static int tezhip;          // which of the two draws now
static int listed;          // the scene is a display list's: its errors come when that is called

static void vertex_colors(int k) {
    static const float c[6][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {0, 1, 1}, {1, 0, 1}};
    gl.Color3f(c[k % 6][0], c[k % 6][1], c[k % 6][2]);
}

static void perspective(void) {
    gl.MatrixMode(GL_PROJECTION);
    gl.LoadIdentity();
    gl.Frustum(-0.5, 0.5, -0.5, 0.5, 1, 20);
    gl.MatrixMode(GL_MODELVIEW);
    gl.LoadIdentity();
    gl.Translatef(0, 0, -4);
}

// A sphere of radius `r` about the origin: quad strips with normals and coordinates.
static int normal_coordinates;     // give the normal as the coordinates
static void sphere(float r, int steps) {
    for (int i = 0; i < steps; i++) {
        gl.Begin(GL_QUAD_STRIP);
        for (int j = 0; j <= 2 * steps; j++) {
            for (int s = 1; s >= 0; s--) {
                float v = (float)(i + s) / steps, u = (float)j / (2 * steps);
                float y = -cosf(v * 3.14159265f), q = sinf(v * 3.14159265f), x = q * cosf(u * 6.2831853f), z = -q * sinf(u * 6.2831853f);
                gl.Normal3f(x, y, z);
                if (normal_coordinates) gl.TexCoord3f(x, y, z);
                else gl.TexCoord2f(u, v);
                gl.Vertex3f(r * x, r * y, r * z);
            }
        }
        gl.End();
    }
}

static void cube(void) {
    static const float n[6][3] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
    gl.Begin(GL_QUADS);
    for (int f = 0; f < 6; f++) {
        const float *a = n[f];
        float u[3] = {a[1], a[2], a[0]}, w[3] = {a[1] * u[2] - a[2] * u[1], a[2] * u[0] - a[0] * u[2], a[0] * u[1] - a[1] * u[0]};
        gl.Normal3f(a[0], a[1], a[2]);
        vertex_colors(f);
        for (int k = 0; k < 4; k++) {
            float s = k == 1 || k == 2 ? 1 : -1, t = k >= 2 ? 1 : -1;
            gl.TexCoord2f((s + 1) / 2, (t + 1) / 2);
            gl.Vertex3f(a[0] + s * u[0] + t * w[0], a[1] + s * u[1] + t * w[1], a[2] + s * u[2] + t * w[2]);
        }
    }
    gl.End();
}

// A checked and shaded 16 by 16 texture of `format` (its components' count `n`), 2D or a rectangle.
static GLuint texture(GLenum target, GLint internal, GLenum format, int n) {
    unsigned char pixels[16 * 16 * 4];
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
        unsigned char *p = pixels + (y * 16 + x) * n;
        const int check = ((x >> 2) ^ (y >> 2)) & 1;
        const unsigned char v[4] = {(unsigned char)(check ? 255 : x * 16), (unsigned char)(y * 16), (unsigned char)(check ? 40 : 200), (unsigned char)(255 - x * 12)};
        for (int k = 0; k < n; k++) p[k] = v[(n == 2 && k == 1) ? 3 : k];
    }
    GLuint t;
    gl.GenTextures(1, &t);
    gl.BindTexture(target, t);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.TexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexImage2D(target, 0, internal, 16, 16, 0, format, GL_UNSIGNED_BYTE, pixels);
    return t;
}

static void textured_quad(float x0, float y0, float x1, float y1, float s, float t) {
    gl.Begin(GL_QUADS);
    gl.TexCoord2f(0, 0); gl.Vertex2f(x0, y0);
    gl.TexCoord2f(s, 0); gl.Vertex2f(x1, y0);
    gl.TexCoord2f(s, t); gl.Vertex2f(x1, y1);
    gl.TexCoord2f(0, t); gl.Vertex2f(x0, y1);
    gl.End();
}

static void scene_primitives(void) {
    static const GLenum modes[10] = {GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_LINE_LOOP, GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN, GL_QUADS, GL_QUAD_STRIP, GL_POLYGON};
    gl.PointSize(5);
    for (int pass = 0; pass < 2; pass++) {
        gl.ShadeModel(pass ? GL_FLAT : GL_SMOOTH);
        for (int m = 0; m < 10; m++) {
            const float cx = -0.8f + 0.4f * (m % 5), cy = (pass ? -0.25f : 0.75f) - 0.5f * (m / 5);
            gl.Begin(modes[m]);
            for (int k = 0; k < 8; k++) {
                const float a = k * 0.785398f + 0.1f;
                vertex_colors(k + m);
                if (modes[m] == GL_TRIANGLE_STRIP || modes[m] == GL_QUAD_STRIP) gl.Vertex2f(cx - 0.15f + 0.1f * (k / 2), cy + (k & 1 ? 0.15f : -0.15f));
                else gl.Vertex2f(cx + 0.17f * cosf(a), cy + 0.2f * sinf(a));
            }
            gl.End();
        }
    }
}

static void scene_attribute_changes(void) {
    // Attributes first given midway: the vertices before keep the value from outside.
    gl.Color3f(0, 1, 0);
    gl.Begin(GL_TRIANGLES);
    gl.Vertex2f(-0.9f, -0.9f); gl.Vertex2f(-0.1f, -0.9f);
    gl.Color4f(1, 0, 0, 1);
    gl.Vertex3f(-0.5f, -0.1f, 0.2f);
    gl.Color3ub(0, 0, 255);
    gl.Vertex2f(0.1f, -0.9f); gl.Vertex4f(1.8f, -1.8f, 0, 2); gl.Vertex2i(1, 0);
    gl.End();
    // The last color is the current one.
    gl.Rectf(-0.9f, 0.1f, -0.1f, 0.9f);
    gl.Color3f(1, 1, 0);
    gl.Rectf(0.1f, 0.1f, 0.9f, 0.9f);
    // More vertices than the first allocation holds.
    gl.Begin(GL_QUADS);
    for (int y = 0; y < 60; y++) for (int x = 0; x < 60; x++) {
        const float u = 0.2f + 0.01f * x, v = 0.2f + 0.01f * y;
        gl.Color4f(x / 60.0f, y / 60.0f, 0.5f, 1);
        gl.Vertex2f(u, v); gl.Vertex2f(u + 0.01f, v); gl.Vertex2f(u + 0.01f, v + 0.01f); gl.Vertex2f(u, v + 0.01f);
    }
    gl.End();
}

static void scene_matrices(void) {
    perspective();
    gl.Enable(GL_DEPTH_TEST);
    gl.Enable(GL_CULL_FACE);
    for (int k = 0; k < 4; k++) {
        gl.PushMatrix();
        gl.Translatef(k & 1 ? 0.9f : -0.9f, k & 2 ? 0.9f : -0.9f, 0);
        gl.Rotatef(30 + 40 * k, 1, 0.5f, 0.2f);
        gl.Rotated(90 * k, 0, 0, 1);
        gl.Scalef(0.45f, 0.3f + 0.1f * k, 0.45f);
        cube();
        gl.PopMatrix();
    }
    static const float shear[16] = {1, 0.3f, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1.5f, 1};
    gl.MultTransposeMatrixf(shear);
    gl.Scalef(0.2f, 0.2f, 0.2f);
    cube();
}

static const float white[4] = {1, 1, 1, 1}, red[4] = {0.9f, 0.2f, 0.1f, 1}, blue[4] = {0.1f, 0.3f, 0.9f, 1}, green[4] = {0.2f, 0.8f, 0.3f, 1};

static void lights(void) {
    static const float directional[4] = {1, 1, 1, 0}, positional[4] = {-2, 1, 2, 1}, spot[4] = {0, 0, 3, 1}, down[3] = {0.1f, -0.1f, -1};
    static const float dim[4] = {0.1f, 0.1f, 0.15f, 1};
    gl.Enable(GL_LIGHTING);
    gl.Enable(GL_LIGHT0);
    gl.Enable(GL_LIGHT3);
    gl.Enable(GL_LIGHT6);
    gl.Lightfv(GL_LIGHT0, GL_POSITION, directional);
    gl.Lightfv(GL_LIGHT0, GL_AMBIENT, dim);
    gl.Lightfv(GL_LIGHT3, GL_POSITION, positional);
    gl.Lightfv(GL_LIGHT3, GL_DIFFUSE, blue);
    gl.Lightfv(GL_LIGHT3, GL_SPECULAR, white);
    gl.Lightf(GL_LIGHT3, GL_LINEAR_ATTENUATION, 0.3f);
    gl.Lightf(GL_LIGHT3, GL_QUADRATIC_ATTENUATION, 0.05f);
    gl.Lightfv(GL_LIGHT6, GL_POSITION, spot);
    gl.Lightfv(GL_LIGHT6, GL_DIFFUSE, red);
    gl.Lightfv(GL_LIGHT6, GL_SPOT_DIRECTION, down);
    gl.Lightf(GL_LIGHT6, GL_SPOT_CUTOFF, 14);
    gl.Lightf(GL_LIGHT6, GL_SPOT_EXPONENT, 20);
}

static void scene_lighting(void) {
    perspective();
    gl.Enable(GL_DEPTH_TEST);
    lights();
    gl.Materialfv(GL_FRONT_AND_BACK, GL_SPECULAR, white);
    gl.Materialf(GL_FRONT_AND_BACK, GL_SHININESS, 24);
    sphere(1.4f, 24);
}

static void scene_lighting_model(void) {
    static const float ambient[4] = {0.3f, 0.25f, 0.2f, 1};
    static const double cut[4] = {0.3, 1, 0.2, 0.2};
    perspective();
    gl.Enable(GL_DEPTH_TEST);
    lights();
    gl.LightModelfv(GL_LIGHT_MODEL_AMBIENT, ambient);
    gl.LightModeli(GL_LIGHT_MODEL_LOCAL_VIEWER, 1);
    gl.LightModeli(GL_LIGHT_MODEL_TWO_SIDE, 1);
    gl.LightModeli(GL_LIGHT_MODEL_COLOR_CONTROL, GL_SEPARATE_SPECULAR_COLOR);
    gl.Materialfv(GL_FRONT, GL_SPECULAR, white);
    gl.Materialf(GL_FRONT, GL_SHININESS, 40);
    gl.Materialfv(GL_BACK, GL_DIFFUSE, blue);
    gl.Materialfv(GL_BACK, GL_AMBIENT, red);
    gl.Materialfv(GL_BACK, GL_EMISSION, red);
    gl.ColorMaterial(GL_FRONT, GL_DIFFUSE);
    gl.Enable(GL_COLOR_MATERIAL);
    gl.Color3f(0.2f, 0.9f, 0.3f);
    gl.ClipPlane(GL_CLIP_PLANE2, cut);
    gl.Enable(GL_CLIP_PLANE2);
    gl.Rotatef(60, 1, 0, 0);
    sphere(1.5f, 24);
}

static void scene_materials(void) {
    // A material changed between a primitive's vertices, and normals scaled.
    perspective();
    lights();
    gl.Begin(GL_TRIANGLE_STRIP);
    for (int k = 0; k < 9; k++) {
        gl.Normal3f(0, 0, 1);
        if (k == 3 || k == 6) gl.Materialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, k == 3 ? red : blue);
        gl.Vertex2f(-1.8f + 0.45f * k, k & 1 ? 1.8f : 0.7f);
    }
    gl.End();
    gl.PushMatrix();
    gl.Translatef(-0.9f, -0.9f, 0);
    gl.Scalef(2, 2, 2);
    gl.Enable(GL_NORMALIZE);
    sphere(0.4f, 12);
    gl.Disable(GL_NORMALIZE);
    gl.PopMatrix();
    gl.Translatef(0.9f, -0.9f, 0);
    gl.Scalef(0.5f, 0.5f, 0.5f);
    gl.Enable(GL_RESCALE_NORMAL);
    sphere(1.6f, 12);
}

static void scene_environments(void) {
    static const GLint formats[7][3] = {{GL_ALPHA, GL_ALPHA, 1}, {GL_LUMINANCE8, GL_LUMINANCE, 1}, {GL_LUMINANCE8_ALPHA8, GL_LUMINANCE_ALPHA, 2}, {GL_INTENSITY8, GL_RED, 1}, {3, GL_RGB, 3},
        {4, GL_RGBA, 4}, {GL_LUMINANCE16, GL_LUMINANCE, 1}};
    static const GLint modes[5] = {GL_REPLACE, GL_MODULATE, GL_BLEND, GL_ADD, GL_DECAL};
    static const float constant[4] = {0.9f, 0.6f, 0.1f, 0.7f};
    gl.Enable(GL_TEXTURE_2D);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gl.TexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, constant);
    gl.Color4f(0.4f, 0.7f, 0.9f, 0.8f);
    for (int f = 0; f < 7; f++) {
        GLuint t = texture(GL_TEXTURE_2D, formats[f][0], formats[f][1], formats[f][2]);
        for (int m = 0; m < 5; m++) {
            // (GL_DECAL is for RGB and RGBA.)
            if (m == 4 && f != 4 && f != 5) continue;
            gl.TexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, modes[m]);
            textured_quad(-1 + f * 0.28f, -1 + m * 0.4f, -1 + f * 0.28f + 0.25f, -1 + m * 0.4f + 0.375f, 1, 1);
        }
        gl.DeleteTextures(1, &t);
    }
}

static void scene_combine(void) {
    static const GLint functions[8] = {GL_REPLACE, GL_MODULATE, GL_ADD, GL_ADD_SIGNED, GL_INTERPOLATE, GL_SUBTRACT, GL_DOT3_RGB, GL_DOT3_RGBA};
    static const float constant[4] = {0.8f, 0.3f, 0.6f, 0.4f};
    texture(GL_TEXTURE_2D, GL_RGBA8, GL_RGBA, 4);
    gl.Enable(GL_TEXTURE_2D);
    gl.TexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE);
    gl.TexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, constant);
    for (int f = 0; f < 8; f++) for (int v = 0; v < 4; v++) {
        gl.TexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB, functions[f]);
        gl.TexEnvi(GL_TEXTURE_ENV, GL_COMBINE_ALPHA, f < 6 ? functions[f] : GL_REPLACE);
        gl.TexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_RGB, v & 1 ? GL_PRIMARY_COLOR : GL_TEXTURE);
        gl.TexEnvi(GL_TEXTURE_ENV, GL_SOURCE1_RGB, v & 1 ? GL_TEXTURE : GL_PREVIOUS);
        gl.TexEnvi(GL_TEXTURE_ENV, GL_SOURCE2_RGB, GL_CONSTANT);
        gl.TexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_RGB, v == 2 ? GL_ONE_MINUS_SRC_COLOR : GL_SRC_COLOR);
        gl.TexEnvi(GL_TEXTURE_ENV, GL_OPERAND1_RGB, v == 3 ? GL_SRC_ALPHA : GL_SRC_COLOR);
        gl.TexEnvi(GL_TEXTURE_ENV, GL_OPERAND2_RGB, v == 1 ? GL_ONE_MINUS_SRC_ALPHA : GL_SRC_COLOR);
        gl.TexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_ALPHA, v == 2 ? GL_ONE_MINUS_SRC_ALPHA : GL_SRC_ALPHA);
        gl.TexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE, v == 3 ? 2 : 1);
        gl.TexEnvf(GL_TEXTURE_ENV, GL_ALPHA_SCALE, v == 2 ? 4 : 1);
        gl.Color4f(0.7f, 0.5f, 0.3f, 0.6f);
        textured_quad(-1 + f * 0.25f, -1 + v * 0.5f, -1 + f * 0.25f + 0.21875f, -1 + v * 0.5f + 0.46875f, 1, 1);
    }
}

static void scene_multitexture(void) {
    texture(GL_TEXTURE_2D, GL_RGBA8, GL_RGBA, 4);
    gl.Enable(GL_TEXTURE_2D);
    gl.ActiveTexture(GL_TEXTURE1);
    texture(GL_TEXTURE_2D, GL_LUMINANCE8, GL_LUMINANCE, 1);
    gl.Enable(GL_TEXTURE_2D);
    gl.TexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_ADD);
    gl.MatrixMode(GL_TEXTURE);
    gl.Translatef(0.5f, 0.5f, 0);
    gl.Rotatef(30, 0, 0, 1);
    gl.Scalef(2, 2, 1);
    gl.MatrixMode(GL_MODELVIEW);
    gl.Color3f(0.6f, 0.8f, 1);
    gl.Begin(GL_QUADS);
    static const float at[4][2] = {{-0.9f, -0.9f}, {0.9f, -0.9f}, {0.9f, 0.9f}, {-0.9f, 0.9f}};
    for (int k = 0; k < 4; k++) {
        gl.MultiTexCoord2f(GL_TEXTURE0, k == 1 || k == 2, k >= 2);
        gl.MultiTexCoord4f(GL_TEXTURE1, k == 1 || k == 2, k >= 2, 0, 1 + 0.5f * k);
        gl.Vertex2f(at[k][0], at[k][1]);
    }
    gl.End();
}

static void scene_generation(void) {
    static const GLint modes[5] = {GL_OBJECT_LINEAR, GL_EYE_LINEAR, GL_SPHERE_MAP, GL_REFLECTION_MAP, GL_NORMAL_MAP};
    static const float s[4] = {0.8f, 0.2f, 0, 0.5f}, t[4] = {0, 0.7f, 0.3f, 0.5f};
    GLuint cube_texture;
    unsigned char face[8 * 8 * 3];
    perspective();
    gl.Enable(GL_DEPTH_TEST);
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3);
    gl.GenTextures(1, &cube_texture);
    gl.BindTexture(GL_TEXTURE_CUBE_MAP, cube_texture);
    gl.TexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    for (int f = 0; f < 6; f++) {
        for (int k = 0; k < 64; k++) { face[3 * k] = f & 1 ? 255 : 60; face[3 * k + 1] = (k & 7) * 32; face[3 * k + 2] = f * 50; }
        gl.TexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_RGB, 8, 8, 0, GL_RGB, GL_UNSIGNED_BYTE, face);
    }
    for (int m = 0; m < 5; m++) {
        gl.PushMatrix();
        gl.Translatef(-1.2f + 1.2f * (m % 3), m < 3 ? 0.8f : -0.8f, 0);
        gl.Rotatef(25, 1, 1, 0);
        gl.TexGenfv(GL_S, GL_OBJECT_PLANE, s);
        gl.TexGenfv(GL_T, GL_OBJECT_PLANE, t);
        gl.TexGenfv(GL_S, GL_EYE_PLANE, s);
        gl.TexGenfv(GL_T, GL_EYE_PLANE, t);
        for (int k = 0; k < (m >= 3 ? 3 : 2); k++) { gl.TexGeni(GL_S + k, GL_TEXTURE_GEN_MODE, modes[m]); gl.Enable(GL_TEXTURE_GEN_S + k); }
        gl.Enable(m >= 3 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D);
        if (m == 4 && !tezhip) {
            // (Apple's draws the normals as the positions under GL_NORMAL_MAP: there the normals are given as coordinates, turned as
            // the modelview matrix turns them.)
            for (int k = 0; k < 3; k++) gl.Disable(GL_TEXTURE_GEN_S + k);
            gl.MatrixMode(GL_TEXTURE);
            gl.Rotatef(25, 1, 1, 0);
            gl.MatrixMode(GL_MODELVIEW);
            normal_coordinates = 1;
        }
        sphere(0.55f, 20);
        normal_coordinates = 0;
        gl.PopMatrix();
    }
}

static void scene_fog(void) {
    static const float color[4] = {0.5f, 0.6f, 0.7f, 1};
    static const GLint modes[4] = {GL_LINEAR, GL_EXP, GL_EXP2, GL_LINEAR};
    perspective();
    gl.Enable(GL_FOG);
    gl.Fogfv(GL_FOG_COLOR, color);
    gl.Fogf(GL_FOG_START, 2);
    gl.Fogf(GL_FOG_END, 9);
    for (int k = 0; k < 4; k++) {
        gl.Fogi(GL_FOG_MODE, modes[k]);
        gl.Fogf(GL_FOG_DENSITY, k == 1 ? 0.25f : 0.2f);
        if (k == 3) gl.Fogi(GL_FOG_COORD_SRC, GL_FOG_COORD);
        const float y = -1.4f + 0.7f * k;
        gl.Begin(GL_QUADS);
        gl.Color3f(1, 0.1f, 0.1f); gl.FogCoordf(0); gl.Vertex3f(-1.5f, y, 2);
        gl.Color3f(0.1f, 1, 0.1f); gl.FogCoordf(5); gl.Vertex3f(3, y, -6);
        gl.FogCoordf(9); gl.Vertex3f(3, y + 1.2f, -6);
        gl.FogCoordf(3); gl.Vertex3f(-1.5f, y + 0.6f, 2);
        gl.End();
    }
}

// A floor the eye stands on: some of its corners are behind the eye, where the distance is not between the corners'.
static void scene_fog_floor(void) {
    static const float color[4] = {0.8f, 0.7f, 0.6f, 1};
    perspective();
    gl.Enable(GL_FOG);
    gl.Fogfv(GL_FOG_COLOR, color);
    gl.Fogi(GL_FOG_MODE, GL_EXP);
    gl.Fogf(GL_FOG_DENSITY, 0.1f);
    gl.Begin(GL_QUADS);
    gl.Color3f(0.1f, 0.3f, 0.9f);
    gl.Vertex3f(-30, -1, 30); gl.Vertex3f(30, -1, 30); gl.Vertex3f(30, -1, -15); gl.Vertex3f(-30, -1, -15);
    gl.End();
}

// GL_APPLE_vertex_array_object: two objects with arrays in the program's own memory.
static void scene_vertex_arrays(void) {
    static const float square[4][4] = {{-0.9f, -0.5f, 0, 1}, {-0.1f, -0.5f, 0, 1}, {-0.1f, 0.5f, 0, 1}, {-0.9f, 0.5f, 0, 1}}, reds[4][4] = {{1, 0, 0, 1}, {1, 0.5f, 0, 1}, {1, 0, 0.5f, 1}, {1, 1, 1, 1}};
    static const float triangle[3][4] = {{0.1f, -0.5f, 0, 1}, {0.9f, -0.5f, 0, 1}, {0.5f, 0.5f, 0, 1}}, blues[3][4] = {{0, 0, 1, 1}, {0, 0.5f, 1, 1}, {0.5f, 1, 1, 1}};
    GLuint n[2];
    gl.GenVertexArraysAPPLE(2, n);
    for (int k = 0; k < 2; k++) {
        gl.BindVertexArrayAPPLE(n[k]);
        gl.VertexPointer(4, GL_FLOAT, 16, k ? triangle : square);
        gl.ColorPointer(4, GL_FLOAT, 16, k ? blues : reds);
        gl.EnableClientState(GL_VERTEX_ARRAY);
        gl.EnableClientState(GL_COLOR_ARRAY);
    }
    gl.BindVertexArrayAPPLE(0);
    gl.VertexPointer(4, GL_FLOAT, 16, (void *)8);
    gl.MatrixMode(GL_MODELVIEW);
    for (int k = 0; k < 2; k++) {
        gl.BindVertexArrayAPPLE(n[0]);
        gl.PushMatrix(); gl.Translatef(0, k ? 0.5f : -0.5f, 0); gl.Scalef(1, 0.8f, 1); gl.DrawArrays(GL_QUADS, 0, 4); gl.PopMatrix();
        gl.BindVertexArrayAPPLE(n[1]);
        gl.PushMatrix(); gl.Translatef(0, k ? 0.5f : -0.5f, 0); gl.Scalef(1, 0.8f, 1); gl.DrawArrays(GL_TRIANGLES, 0, 3); gl.PopMatrix();
    }
    gl.BindVertexArrayAPPLE(0);
    if (!listed) gl.DeleteVertexArraysAPPLE(2, n);
}

// A list with a whole primitive, called in one: its glEnd ends that.
static void scene_list_within(void) {
    const GLuint n = gl.GenLists(1);
    gl.NewList(n, GL_COMPILE);
    for (int k = 0; k < 2; k++) {
        gl.Begin(GL_TRIANGLES);
        for (int j = 0; j < 3; j++) { vertex_colors(j + 2 * k); gl.Vertex2f(-0.5f + k + (j == 1 ? 0.4f : j == 2 ? 0.2f : 0), j == 2 ? 0.5f : -0.5f); }
        gl.End();
    }
    gl.EndList();
    gl.Begin(GL_TRIANGLES);
    gl.Color3f(1, 1, 1); gl.Vertex2f(-0.9f, 0.9f); gl.Vertex2f(-0.9f, -0.9f); gl.Vertex2f(-0.6f, 0.9f);
    gl.CallList(n);
    EXPECT(gl.GetError() == GL_INVALID_OPERATION);
    gl.Begin(GL_LINES); gl.Vertex2f(-0.95f, 0.8f); gl.Vertex2f(0.95f, 0.75f); gl.End();
    gl.DeleteLists(n, 1);
}

static void scene_alpha(void) {
    gl.Enable(GL_ALPHA_TEST);
    for (int f = 0; f < 8; f++) {
        gl.AlphaFunc(GL_NEVER + f, 0.5f);
        const float x = -1 + 0.25f * f;
        gl.Begin(GL_QUADS);
        gl.Color4f(1, 0.5f, 0.2f, 0); gl.Vertex2f(x, -0.9f); gl.Vertex2f(x + 0.2f, -0.9f);
        gl.Color4f(0.2f, 0.5f, 1, 1); gl.Vertex2f(x + 0.2f, 0.9f); gl.Vertex2f(x, 0.9f);
        gl.End();
    }
}

static void scene_arrays(void) {
    static const float positions[12][3] = {{-0.9f, -0.9f, 0}, {-0.2f, -0.9f, 0}, {-0.2f, -0.2f, 0}, {-0.9f, -0.2f, 0}, {0.2f, -0.9f, 0}, {0.9f, -0.9f, 0}, {0.9f, -0.2f, 0}, {0.2f, -0.2f, 0},
        {-0.9f, 0.2f, 0}, {-0.2f, 0.2f, 0}, {-0.2f, 0.9f, 0}, {-0.9f, 0.9f, 0}};
    static const unsigned char colors[12][4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 0, 255}, {0, 255, 255, 255}, {255, 0, 255, 255}, {255, 255, 255, 255},
        {90, 90, 90, 255}, {255, 128, 0, 255}, {0, 128, 255, 255}, {128, 255, 0, 255}, {128, 0, 255, 255}};
    static const unsigned short order[8] = {3, 2, 1, 0, 8, 9, 10, 11};
    gl.EnableClientState(GL_VERTEX_ARRAY);
    gl.EnableClientState(GL_COLOR_ARRAY);
    gl.VertexPointer(3, GL_FLOAT, 0, positions);
    gl.ColorPointer(4, GL_UNSIGNED_BYTE, 0, colors);
    gl.DrawElements(GL_QUADS, 8, GL_UNSIGNED_SHORT, order);
    // The current color where the array is off, from a buffer.
    GLuint b;
    gl.GenBuffers(1, &b);
    gl.BindBuffer(GL_ARRAY_BUFFER, b);
    gl.BufferData(GL_ARRAY_BUFFER, sizeof positions, positions, GL_STATIC_DRAW);
    gl.VertexPointer(3, GL_FLOAT, 0, 0);
    gl.DisableClientState(GL_COLOR_ARRAY);
    gl.Color3f(0.3f, 0.9f, 0.6f);
    gl.DrawArrays(GL_POLYGON, 4, 4);
    gl.BindBuffer(GL_ARRAY_BUFFER, 0);
    // glInterleavedArrays, doubles and shorts, and glArrayElement.
    static const struct { unsigned char c[4]; float v[3]; } packed[3] = {{{255, 0, 0, 255}, {0.2f, 0.2f, 0}}, {{0, 0, 255, 255}, {0.9f, 0.2f, 0}}, {{0, 255, 0, 255}, {0.2f, 0.9f, 0}}};
    gl.InterleavedArrays(GL_C4UB_V3F, 0, packed);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
    static const double doubles[3][2] = {{0.9, 0.3}, {0.9, 0.9}, {0.3, 0.9}};
    gl.DisableClientState(GL_COLOR_ARRAY);
    gl.VertexPointer(2, GL_DOUBLE, 0, doubles);
    gl.Begin(GL_TRIANGLES);
    for (int k = 0; k < 3; k++) { vertex_colors(k); gl.ArrayElement(k); }
    gl.End();
    gl.DeleteBuffers(1, &b);
}

static void scene_array_textures(void) {
    // Coordinates of two units, one an array of four, with lighting's normals as bytes.
    static const float at[4][3] = {{-0.9f, -0.9f, 0}, {0.9f, -0.9f, 0}, {0.9f, 0.9f, 0}, {-0.9f, 0.9f, 0}}, first[4][2] = {{0, 0}, {2, 0}, {2, 2}, {0, 2}};
    static const float second[4][4] = {{0, 0, 0, 1}, {2, 0, 0, 2}, {3, 3, 0, 3}, {0, 1, 0, 1}};
    static const signed char normals[4][4] = {{0, 0, 127, 0}, {60, 0, 100, 0}, {0, 60, 100, 0}, {-60, 0, 100, 0}};
    static const unsigned char order[6] = {0, 1, 2, 0, 2, 3};
    lights();
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3);
    gl.Enable(GL_TEXTURE_2D);
    gl.ActiveTexture(GL_TEXTURE1);
    texture(GL_TEXTURE_2D, GL_INTENSITY8, GL_LUMINANCE, 1);
    gl.Enable(GL_TEXTURE_2D);
    gl.EnableClientState(GL_VERTEX_ARRAY);
    gl.EnableClientState(GL_NORMAL_ARRAY);
    gl.EnableClientState(GL_TEXTURE_COORD_ARRAY);
    gl.VertexPointer(3, GL_FLOAT, 0, at);
    gl.NormalPointer(GL_BYTE, 4, normals);
    gl.TexCoordPointer(2, GL_FLOAT, 0, first);
    gl.ClientActiveTexture(GL_TEXTURE1);
    gl.EnableClientState(GL_TEXTURE_COORD_ARRAY);
    gl.TexCoordPointer(4, GL_FLOAT, 0, second);
    gl.DrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_BYTE, order);
}

static void scene_points(void) {
    static const float falls[3] = {0, 0, 0.02f};
    perspective();
    gl.PointSize(12);
    gl.PointParameterfv(GL_POINT_DISTANCE_ATTENUATION, falls);
    gl.PointParameterf(GL_POINT_SIZE_MIN, 3);
    gl.Begin(GL_POINTS);
    for (int k = 0; k < 12; k++) { vertex_colors(k); gl.Vertex3f(-1.5f + 0.27f * k, 1.2f, 1 - k); }
    gl.End();
    static const float none[3] = {1, 0, 0};
    gl.PointParameterfv(GL_POINT_DISTANCE_ATTENUATION, none);
    texture(GL_TEXTURE_2D, GL_RGBA8, GL_RGBA, 4);
    gl.Enable(GL_TEXTURE_2D);
    gl.Enable(GL_POINT_SPRITE);
    gl.TexEnvi(GL_POINT_SPRITE, GL_COORD_REPLACE, 1);
    gl.PointSize(32);
    gl.Color3f(1, 1, 1);
    gl.Begin(GL_POINTS);
    gl.Vertex3f(-1, -0.5f, 0); gl.Vertex3f(1, -0.5f, 0);
    gl.End();
}

static void scene_secondary(void) {
    gl.Enable(GL_COLOR_SUM);
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3);
    gl.Enable(GL_TEXTURE_2D);
    gl.Begin(GL_QUADS);
    gl.Color3f(1, 1, 1);
    gl.SecondaryColor3f(0.5f, 0, 0); gl.TexCoord2f(0, 0); gl.Vertex2f(-0.9f, -0.9f);
    gl.SecondaryColor3f(0, 0.5f, 0); gl.TexCoord2f(1, 0); gl.Vertex2f(0.9f, -0.9f);
    gl.SecondaryColor3f(0, 0, 0.5f); gl.TexCoord2f(1, 1); gl.Vertex2f(0.9f, 0.9f);
    gl.SecondaryColor3f(0.5f, 0.5f, 0.5f); gl.TexCoord2f(0, 1); gl.Vertex2f(-0.9f, 0.9f);
    gl.End();
}

static void scene_targets(void) {
    // One- and three-dimensional textures, a depth texture compared and read, mipmaps made as the base level changes.
    unsigned char line[8 * 3], box[4 * 4 * 4 * 3], base[32 * 32 * 3];
    float depths[64];
    GLuint t[4];
    gl.GenTextures(4, t);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (int k = 0; k < 24; k++) line[k] = (unsigned char)(k * 10);
    for (int k = 0; k < 192; k++) box[k] = (unsigned char)(k * 53);
    for (int k = 0; k < 64; k++) depths[k] = k / 64.0f;
    for (int k = 0; k < 32 * 32; k++) { base[3 * k] = (k & 8) ? 255 : 0; base[3 * k + 1] = (k & 256) ? 255 : 0; base[3 * k + 2] = 100; }
    gl.BindTexture(GL_TEXTURE_1D, t[0]);
    gl.TexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexImage1D(GL_TEXTURE_1D, 0, GL_RGB, 8, 0, GL_RGB, GL_UNSIGNED_BYTE, line);
    gl.Enable(GL_TEXTURE_1D);
    textured_quad(-1, -1, -0.1f, -0.1f, 1, 1);
    gl.BindTexture(GL_TEXTURE_3D, t[1]);
    gl.TexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexImage3D(GL_TEXTURE_3D, 0, GL_RGB, 4, 4, 4, 0, GL_RGB, GL_UNSIGNED_BYTE, box);
    gl.Enable(GL_TEXTURE_3D);       // (over the 1D texture, still enabled)
    gl.Begin(GL_QUADS);
    gl.TexCoord3f(0, 0, 0.1f); gl.Vertex2f(0.1f, -1);
    gl.TexCoord3f(1, 0, 0.1f); gl.Vertex2f(1, -1);
    gl.TexCoord3f(1, 1, 0.9f); gl.Vertex2f(1, -0.1f);
    gl.TexCoord3f(0, 1, 0.9f); gl.Vertex2f(0.1f, -0.1f);
    gl.End();
    gl.Disable(GL_TEXTURE_3D);
    gl.BindTexture(GL_TEXTURE_2D, t[2]);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 8, 8, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    gl.Enable(GL_TEXTURE_2D);
    textured_quad(-1, 0.05f, -0.55f, 0.5f, 1, 1);
    gl.TexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_INTENSITY);
    textured_quad(-0.5f, 0.05f, -0.1f, 0.5f, 1, 1);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_R_TO_TEXTURE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    gl.TexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE);
    gl.Begin(GL_QUADS);
    gl.TexCoord3f(0, 0, 0.4f); gl.Vertex2f(-1, 0.55f);
    gl.TexCoord3f(1, 0, 0.4f); gl.Vertex2f(-0.55f, 0.55f);
    gl.TexCoord3f(1, 1, 0.6f); gl.Vertex2f(-0.55f, 1);
    gl.TexCoord3f(0, 1, 0.6f); gl.Vertex2f(-1, 1);
    gl.End();
    gl.BindTexture(GL_TEXTURE_2D, t[3]);
    gl.TexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, 1);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 32, 32, 0, GL_RGB, GL_UNSIGNED_BYTE, base);
    textured_quad(0, 0, 0.5f, 0.5f, 1, 1);
    gl.TexEnvf(GL_TEXTURE_FILTER_CONTROL, GL_TEXTURE_LOD_BIAS, 2);
    textured_quad(0.5f, 0.5f, 1, 1, 1, 1);
}

static GLuint program(const char *vs, const char *fs) {
    GLuint p = gl.CreateProgram();
    const char *texts[2] = {vs, fs};
    char log[2048] = "";
    GLint ok;
    for (int k = 0; k < 2; k++) {
        if (!texts[k]) continue;
        GLuint s = gl.CreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        gl.ShaderSource(s, 1, &texts[k], NULL);
        gl.CompileShader(s);
        gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
        gl.GetShaderInfoLog(s, sizeof log, NULL, log);
        if (!ok) { fprintf(stderr, "compile failed:\n%s\n", log); exit(1); }
        gl.AttachShader(p, s);
    }
    gl.BindAttribLocation(p, 5, "shift");
    gl.LinkProgram(p);
    gl.GetProgramiv(p, GL_LINK_STATUS, &ok);
    gl.GetProgramInfoLog(p, sizeof log, NULL, log);
    if (!ok) { fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    return p;
}

static void scene_programs(void) {
    // A shader reading the old state and attributes beside its own, then fixed function again.
    static const char *vs = "#version 120\nattribute vec2 shift;\nvarying vec3 n;\nvarying vec3 p;\nvoid main() {\n  n = gl_NormalMatrix * gl_Normal;\n  p = vec3(gl_ModelViewMatrix * gl_Vertex);\n"
        "  gl_FrontColor = gl_Color;\n  gl_TexCoord[0] = gl_TextureMatrix[0] * gl_MultiTexCoord0;\n  gl_Position = ftransform() + vec4(shift, 0.0, 0.0);\n}\n";
    static const char *fs = "#version 120\nuniform sampler2D image;\nvarying vec3 n;\nvarying vec3 p;\nvoid main() {\n  vec3 l = normalize(gl_LightSource[3].position.xyz - p);\n"
        "  float d = max(dot(normalize(n), l), 0.0);\n  vec4 c = gl_FrontLightModelProduct.sceneColor + gl_FrontLightProduct[3].diffuse * d + gl_LightSource[0].ambient;\n"
        "  float s = pow(max(dot(reflect(-l, normalize(n)), normalize(-p)), 0.0), gl_FrontMaterial.shininess);\n"
        "  gl_FragColor = vec4((c.rgb + s * gl_LightSource[3].specular.rgb) * texture2D(image, gl_TexCoord[0].st).rgb * gl_Color.rgb + gl_Fog.color.rgb * 0.2, 1.0);\n}\n";
    static const float fog[4] = {0.2f, 0.5f, 0.9f, 1};
    perspective();
    gl.Enable(GL_DEPTH_TEST);
    lights();
    gl.Fogfv(GL_FOG_COLOR, fog);
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3);
    gl.Materialfv(GL_FRONT, GL_DIFFUSE, red);
    gl.Materialf(GL_FRONT, GL_SHININESS, 30);
    GLuint p = program(vs, fs);
    gl.UseProgram(p);
    gl.Uniform1i(gl.GetUniformLocation(p, "image"), 0);
    gl.Color3f(1, 0.9f, 0.8f);
    gl.VertexAttrib2f(5, -1.6f, 1.5f);
    sphere(0.8f, 16);
    gl.Materialfv(GL_FRONT, GL_DIFFUSE, blue);
    gl.MatrixMode(GL_TEXTURE);
    gl.Scalef(3, 3, 1);
    gl.MatrixMode(GL_MODELVIEW);
    gl.VertexAttrib2f(5, 1.6f, 1.5f);
    sphere(0.8f, 16);
    gl.UseProgram(0);
    gl.Enable(GL_TEXTURE_2D);
    gl.Translatef(0, -0.8f, 0);
    sphere(0.8f, 16);
    gl.DeleteProgram(p);
}

// Programs of one shader, the other stage fixed function's; and what fixed function does around shaders. Each part in a cell of
// a grid of `n` by `n`.
static void cell(int n, int k) {
    const int s = SIZE / n;
    gl.Viewport(k % n * s, k / n * s, s, s);
}

static void colored_quad(float z) {
    gl.Begin(GL_QUADS);
    for (int k = 0; k < 4; k++) {
        const float x = k == 1 || k == 2 ? 0.9f : -0.9f, y = k > 1 ? 0.9f : -0.9f;
        vertex_colors(k);
        gl.MultiTexCoord2f(GL_TEXTURE0, x, y);
        gl.MultiTexCoord2f(GL_TEXTURE1, y, x);
        gl.Vertex3f(x, y, z);
    }
    gl.End();
}

static void scene_fragment_programs(void) {
    static const float fog[4] = {0.9f, 0.7f, 0.2f, 1}, plane[4] = {0.7f, 0.2f, 0, 0.1f};
    static const char *lit = "void main() { gl_FragColor = vec4(gl_Color.rgb * 0.8 + 0.1, 1.0); }\n";
    static const char *textured = "#version 120\nuniform sampler2D a, b;\nuniform vec4 tint;\nvoid main() { gl_FragColor = vec4(texture2D(a, gl_TexCoord[0].st).rgb * tint.rgb + texture2D(b, gl_TexCoord[1].st).rgb * gl_Color.rgb, 1.0); }\n";
    static const char *fogged = "void main() { gl_FragColor = vec4(mix(gl_Fog.color.rgb, gl_Color.rgb, clamp(exp(-gl_Fog.density * abs(gl_FogFragCoord)), 0.0, 1.0)), 1.0); }\n";
    static const char *shining = "#version 110\nvoid main() { gl_FragColor = vec4(gl_Color.rgb * 0.5 + gl_SecondaryColor.rgb, 1.0); }\n";
    GLuint p[4] = {program(NULL, lit), program(NULL, textured), program(NULL, fogged), program(NULL, shining)};
    gl.Enable(GL_DEPTH_TEST);
    // Lit vertices.
    cell(3, 0);
    perspective();
    lights();
    gl.UseProgram(p[0]);
    sphere(1.4f, 12);
    // Both sides lit, the back's materials its own.
    cell(3, 1);
    gl.LightModeli(GL_LIGHT_MODEL_TWO_SIDE, 1);
    gl.Materialfv(GL_FRONT, GL_DIFFUSE, red);
    gl.Materialfv(GL_BACK, GL_DIFFUSE, blue);
    gl.PushMatrix();
    gl.Rotatef(40, 1, 0, 0);
    gl.Begin(GL_TRIANGLE_STRIP);
    for (int k = 0; k < 14; k++) {
        const float a = k / 2 * 1.04719755f;
        gl.Normal3f(cosf(a), 0, sinf(a));
        gl.Vertex3f(1.3f * cosf(a), k % 2 ? 0.9f : -0.9f, 1.3f * sinf(a));
    }
    gl.End();
    gl.PopMatrix();
    gl.LightModeli(GL_LIGHT_MODEL_TWO_SIDE, 0);
    // The specular color apart.
    cell(3, 2);
    gl.LightModeli(GL_LIGHT_MODEL_COLOR_CONTROL, GL_SEPARATE_SPECULAR_COLOR);
    gl.Materialfv(GL_FRONT, GL_SPECULAR, white);
    gl.Materialf(GL_FRONT, GL_SHININESS, 20);
    gl.UseProgram(p[3]);
    sphere(1.4f, 12);
    // Materials between vertices.
    cell(3, 3);
    gl.UseProgram(p[0]);
    gl.Begin(GL_TRIANGLE_STRIP);
    for (int k = 0; k < 8; k++) {
        gl.Materialfv(GL_FRONT, GL_DIFFUSE, k % 3 == 0 ? red : k % 3 == 1 ? green : blue);
        gl.Normal3f(0, 0, 1);
        gl.Vertex3f(k / 2 * 0.8f - 1.2f, k % 2 ? 1 : -1, 0);
    }
    gl.End();
    gl.Disable(GL_LIGHTING);
    gl.MatrixMode(GL_PROJECTION);
    gl.LoadIdentity();
    gl.MatrixMode(GL_MODELVIEW);
    gl.LoadIdentity();
    // Two units' coordinates: one through its matrix, one generated, whatever textures are enabled.
    cell(3, 4);
    gl.ActiveTexture(GL_TEXTURE1);
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3);
    gl.TexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
    gl.TexGenfv(GL_S, GL_OBJECT_PLANE, plane);
    gl.Enable(GL_TEXTURE_GEN_S);
    gl.ActiveTexture(GL_TEXTURE0);
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3);
    gl.MatrixMode(GL_TEXTURE);
    gl.Scalef(0.5f, 0.7f, 1);
    gl.MatrixMode(GL_MODELVIEW);
    gl.UseProgram(p[1]);
    gl.Uniform1i(gl.GetUniformLocation(p[1], "a"), 0);
    gl.Uniform1i(gl.GetUniformLocation(p[1], "b"), 1);
    gl.Uniform4f(gl.GetUniformLocation(p[1], "tint"), 0.3f, 0.6f, 0.4f, 1);
    colored_quad(0);
    // ... the uniform changed, and the matrix.
    cell(3, 5);
    gl.Uniform4f(gl.GetUniformLocation(p[1], "tint"), 0.8f, 0.1f, 0.2f, 1);
    gl.MatrixMode(GL_TEXTURE);
    gl.LoadIdentity();
    gl.MatrixMode(GL_MODELVIEW);
    colored_quad(0);
    // The fog coordinate, of the depth and then of the vertices; the fog itself is off. (Apple's is the eye coordinate with its
    // sign, negative before the eye, where GL has a distance.)
    gl.UseProgram(p[2]);
    gl.Fogf(GL_FOG_DENSITY, 0.9f);
    gl.Fogfv(GL_FOG_COLOR, fog);
    cell(3, 6);
    perspective();
    gl.Fogf(GL_FOG_DENSITY, 0.2f);
    gl.Begin(GL_TRIANGLE_STRIP);
    for (int k = 0; k < 4; k++) { gl.Color3f(0, 0.4f, 1); gl.Vertex3f(k % 2 ? 0.9f : -0.9f, k / 2 ? 0.9f : -0.9f, k % 2 ? 0.9f : -4); }
    gl.End();
    cell(3, 7);
    gl.Fogi(GL_FOG_COORD_SRC, GL_FOG_COORD);
    gl.Begin(GL_TRIANGLE_STRIP);
    for (int k = 0; k < 4; k++) { gl.FogCoordf(k * 0.8f); gl.Vertex3f(k % 2 ? 0.9f : -0.9f, k / 2 ? 0.9f : -0.9f, 0); }
    gl.End();
    // Unlit, the secondary color as given; from arrays.
    cell(3, 8);
    gl.UseProgram(p[3]);
    static const float vertices[] = {-0.9f, -0.9f, 0.9f, -0.9f, -0.9f, 0.9f, 0.9f, 0.9f};
    gl.SecondaryColor3f(0.1f, 0.5f, 0.2f);
    gl.Color3f(1, 0.4f, 0);
    gl.EnableClientState(GL_VERTEX_ARRAY);
    gl.VertexPointer(2, GL_FLOAT, 0, vertices);
    gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    gl.DisableClientState(GL_VERTEX_ARRAY);
    gl.UseProgram(0);
    for (int k = 0; k < 4; k++) gl.DeleteProgram(p[k]);
}

static void scene_vertex_programs(void) {
    static const float fog[4] = {0.9f, 0.7f, 0.2f, 1};
    static const char *plain = "uniform vec4 shift;\nvoid main() {\n  gl_FrontColor = gl_Color * 1.5;\n  gl_TexCoord[0] = gl_MultiTexCoord0 * 0.5 + 0.5;\n  gl_TexCoord[1] = vec4(gl_Vertex.yx * 1.5, 0.0, 2.0);\n"
        "  gl_FrontSecondaryColor = vec4(0.4, 0.0, gl_Vertex.x, 0.0);\n  gl_FogFragCoord = gl_Vertex.x + 1.0;\n  gl_Position = ftransform() + shift;\n}\n";
    GLuint p = program(plain, NULL);
    gl.UseProgram(p);
    // The colors alone.
    cell(3, 0);
    colored_quad(0);
    cell(3, 1);
    gl.Uniform4f(gl.GetUniformLocation(p, "shift"), 0.4f, 0.3f, 0, 0);
    colored_quad(0);
    gl.Uniform4f(gl.GetUniformLocation(p, "shift"), 0, 0, 0, 0);
    // A texture's function, then two units'.
    cell(3, 2);
    texture(GL_TEXTURE_2D, GL_RGBA8, GL_RGBA, 4);
    gl.Enable(GL_TEXTURE_2D);
    colored_quad(0);
    cell(3, 3);
    gl.ActiveTexture(GL_TEXTURE1);
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3);
    gl.Enable(GL_TEXTURE_2D);
    gl.TexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_ADD);
    colored_quad(0);
    // The secondary color summed.
    cell(3, 4);
    gl.Enable(GL_COLOR_SUM);
    colored_quad(0);
    gl.Disable(GL_COLOR_SUM);
    gl.Disable(GL_TEXTURE_2D);
    gl.ActiveTexture(GL_TEXTURE0);
    // Fog of the coordinate the shader gives.
    cell(3, 5);
    gl.Fogfv(GL_FOG_COLOR, fog);
    gl.Fogi(GL_FOG_MODE, GL_LINEAR);
    gl.Fogf(GL_FOG_START, 0.2f);
    gl.Fogf(GL_FOG_END, 1.6f);
    gl.Enable(GL_FOG);
    colored_quad(0);
    gl.Disable(GL_FOG);
    // The alpha test of the texture's.
    cell(3, 6);
    gl.Enable(GL_ALPHA_TEST);
    gl.AlphaFunc(GL_GREATER, 0.5f);
    colored_quad(0);
    gl.Disable(GL_ALPHA_TEST);
    gl.Disable(GL_TEXTURE_2D);
    // Flat, and from arrays.
    cell(3, 7);
    gl.ShadeModel(GL_FLAT);
    colored_quad(0);
    cell(3, 8);
    static const float vertices[] = {-0.9f, -0.9f, 0.9f, -0.9f, -0.9f, 0.9f, 0.9f, 0.9f}, colors[] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0};
    gl.EnableClientState(GL_VERTEX_ARRAY);
    gl.EnableClientState(GL_COLOR_ARRAY);
    gl.VertexPointer(2, GL_FLOAT, 0, vertices);
    gl.ColorPointer(3, GL_FLOAT, 0, colors);
    gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    gl.DisableClientState(GL_VERTEX_ARRAY);
    gl.DisableClientState(GL_COLOR_ARRAY);
    gl.UseProgram(0);
    gl.DeleteProgram(p);
}

static const char *pass_vertex = "varying vec2 at;\nvoid main() { at = gl_Vertex.xy; gl_FrontColor = gl_Color; gl_BackColor = vec4(1.0) - gl_Color; gl_FrontSecondaryColor = vec4(0.3, 0.0, 0.0, 0.0);\n"
    "  gl_BackSecondaryColor = vec4(0.0, 0.0, 0.3, 0.0); gl_TexCoord[0] = vec4(0.3, 0.8, 0.0, 1.0); gl_TexCoord[1] = vec4(0.6, 0.1, 0.0, 1.0); gl_Position = ftransform(); gl_PointSize = 20.0; }\n";

static void scene_alpha_programs(void) {
    static const GLenum functions[8] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    // Alphas of eighths, exactly; the depth of what the test drops is not written.
    GLuint p = program(pass_vertex, "uniform float scale;\nvarying vec2 at;\nvoid main() { gl_FragColor = vec4(gl_Color.rgb, floor((at.x + 1.0) * 4.0) * scale); }\n");
    GLuint q = program(pass_vertex, "varying vec2 at;\nvoid main() { gl_FragData[0] = vec4(gl_Color.rgb, at.y); }\n");
    gl.UseProgram(p);
    if (!listed) {
        gl.Uniform4f(gl.GetUniformLocation(p, "scale"), 0, 0, 0, 0);       // (of another type: an error, nothing set)
        EXPECT(gl.GetError() == GL_INVALID_OPERATION);
    }
    gl.Uniform1f(gl.GetUniformLocation(p, "scale"), 0.125f);
    gl.Enable(GL_DEPTH_TEST);
    cell(4, 0);
    colored_quad(0);
    gl.Enable(GL_ALPHA_TEST);
    for (int k = 0; k < 8; k++) {
        cell(4, 1 + k);
        gl.AlphaFunc(functions[k], 0.5f);
        colored_quad(-0.5f);
        gl.Color3f(0.4f, 0.4f, 0.4f);
        gl.Disable(GL_ALPHA_TEST);
        gl.Rectf(-1, -1, 1, 1);
        gl.Enable(GL_ALPHA_TEST);
    }
    // The reference moved between draws, then another program.
    gl.AlphaFunc(GL_GEQUAL, 0.25f);
    cell(4, 9);
    colored_quad(0);
    gl.AlphaFunc(GL_GEQUAL, 0.75f);
    cell(4, 10);
    colored_quad(0);
    gl.UseProgram(q);
    cell(4, 11);
    colored_quad(0);
    gl.Disable(GL_ALPHA_TEST);
    cell(4, 12);
    colored_quad(0);
    // Its uniforms after the test took its place in the block.
    gl.Enable(GL_ALPHA_TEST);
    gl.UseProgram(p);
    gl.Uniform1f(gl.GetUniformLocation(p, "scale"), 0.25f);
    cell(4, 13);
    colored_quad(0);
    gl.UseProgram(0);
    gl.DeleteProgram(p);
    gl.DeleteProgram(q);
}

static void shapes(void) {
    static const GLenum modes[6] = {GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN, GL_QUADS, GL_QUAD_STRIP, GL_POLYGON};
    static const float at[6][8][2] = {{{-0.9f, -0.9f}, {0.9f, -0.9f}, {-0.9f, 0.9f}, {0.9f, -0.7f}, {0.9f, 0.9f}, {-0.7f, 0.9f}}, {{-0.9f, -0.9f}, {-0.9f, 0.9f}, {-0.3f, -0.9f}, {-0.3f, 0.9f}, {0.3f, -0.9f}, {0.3f, 0.9f}},
        {{-0.9f, -0.9f}, {0.9f, -0.9f}, {0.9f, 0.1f}, {0.3f, 0.6f}, {-0.2f, 0.9f}, {-0.9f, 0.9f}}, {{-0.9f, -0.9f}, {0, -0.9f}, {0, 0.9f}, {-0.9f, 0.9f}, {0.1f, -0.9f}, {0.9f, -0.9f}, {0.9f, 0.9f}, {0.1f, 0.9f}},
        {{-0.9f, 0.9f}, {-0.9f, -0.9f}, {0, 0.9f}, {0, -0.9f}, {0.9f, 0.9f}, {0.9f, -0.9f}}, {{-0.9f, -0.9f}, {0.9f, -0.9f}, {0.9f, 0.1f}, {0.3f, 0.9f}, {-0.9f, 0.9f}}};
    static const int counts[6] = {6, 6, 6, 8, 6, 5};
    for (int s = 0; s < 6; s++) {
        cell(3, s);
        gl.Begin(modes[s]);
        for (int k = 0; k < counts[s]; k++) { vertex_colors(k); gl.Vertex2f(at[s][k][0], at[s][k][1]); }
        gl.End();
    }
}

static void scene_flat_programs(void) {
    // The shade model of a program's colors, front and secondary: changed with the program kept, then a program of one shader.
    GLuint p = program(pass_vertex, "varying vec2 at;\nvoid main() { gl_FragColor = vec4(gl_Color.rgb * (0.7 + 0.3 * at.x) + gl_SecondaryColor.rgb, 1.0); }\n");
    GLuint q = program(NULL, "void main() { gl_FragColor = vec4(gl_Color.gbr, 1.0); }\n");
    gl.UseProgram(p);
    gl.ShadeModel(GL_FLAT);
    shapes();
    cell(3, 6);
    gl.ShadeModel(GL_SMOOTH);
    colored_quad(0);
    gl.ShadeModel(GL_FLAT);
    gl.UseProgram(q);
    cell(3, 7);
    colored_quad(0);
    cell(3, 8);
    gl.ShadeModel(GL_SMOOTH);
    colored_quad(0);
    gl.UseProgram(0);
    gl.DeleteProgram(p);
    gl.DeleteProgram(q);
}

static void scene_two_sides(void) {
    GLuint p = program(pass_vertex, "void main() { gl_FragColor = vec4(gl_Color.rgb * 0.7 + gl_SecondaryColor.rgb, 1.0); }\n");
    GLuint q = program(pass_vertex, "void main() { gl_FragColor = gl_FrontFacing ? gl_Color : gl_Color.brga; }\n");
    GLuint r = program(pass_vertex, NULL);
    const GLuint programs[3] = {p, q, r};
    for (int k = 0; k < 16; k++) {
        gl.UseProgram(programs[k % 4 < 3 ? k % 4 : 0]);
        if (k & 4) gl.Enable(GL_VERTEX_PROGRAM_TWO_SIDE); else gl.Disable(GL_VERTEX_PROGRAM_TWO_SIDE);
        gl.ShadeModel(k % 4 == 3 ? GL_FLAT : GL_SMOOTH);
        gl.FrontFace(k & 8 ? GL_CW : GL_CCW);
        cell(4, k);
        gl.Begin(GL_TRIANGLES);
        // One each way.
        vertex_colors(0); gl.Vertex2f(-0.9f, -0.9f); vertex_colors(1); gl.Vertex2f(0.8f, -0.9f); vertex_colors(2); gl.Vertex2f(-0.9f, 0.8f);
        vertex_colors(3); gl.Vertex2f(0.9f, 0.9f); vertex_colors(4); gl.Vertex2f(0.9f, -0.8f); vertex_colors(5); gl.Vertex2f(-0.8f, 0.9f);
        gl.End();
    }
    gl.UseProgram(0);
    for (int k = 0; k < 3; k++) gl.DeleteProgram(programs[k]);
}

static void scene_sprites(void) {
    // Point sprites' coordinates in gl_TexCoord, as programs older than gl_PointCoord read them.
    GLuint p = program(pass_vertex, "void main() { gl_FragColor = vec4(gl_TexCoord[0].st, gl_TexCoord[1].s, 1.0); }\n");
    GLuint q = program(NULL, "void main() { gl_FragColor = vec4(gl_TexCoord[0].st, gl_Color.b, 1.0); }\n");
    GLuint r = program(pass_vertex, NULL);
    const GLuint programs[3] = {p, q, r};
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3);
    // (Two pixels a texel: none is taken at an edge.)
    gl.PointSize(32);
    for (int k = 0; k < 9; k++) {
        gl.UseProgram(programs[k % 3]);
        if (k / 3) gl.Enable(GL_POINT_SPRITE);
        gl.TexEnvi(GL_POINT_SPRITE, GL_COORD_REPLACE, 1);
        if (k / 3 == 2) gl.PointParameterf(GL_POINT_SPRITE_COORD_ORIGIN, GL_LOWER_LEFT);
        if (k % 3 == 2) gl.Enable(GL_TEXTURE_2D);
        cell(3, k);
        gl.Color3f(1, 0.9f, 0.8f);
        gl.TexCoord2f(0.2f, 0.6f);
        gl.Begin(GL_POINTS);
        gl.Vertex2f(0, 0);
        gl.End();
        gl.Disable(GL_TEXTURE_2D);
    }
    gl.UseProgram(0);
    for (int k = 0; k < 3; k++) gl.DeleteProgram(programs[k]);
}

static void scene_queries(void) {
    // What the state reads back as, drawn as a color for each value within a thousandth of what is expected.
    static const float at[4] = {1, 2, 3, 1}, plane[4] = {1, 0, 0, 2};
    float v[16];
    double d[4];
    int bad = 0;
    GLint i[2];
#define SAME(x, y) do { if (fabs((double)(x) - (y)) > 1e-3) { bad++; fprintf(stderr, "%s:%d: %s is %g, expected %g\n", tezhip ? "tezhip" : "apple", __LINE__, #x, (double)(x), (double)(y)); } } while (0)
    gl.MatrixMode(GL_MODELVIEW);
    gl.Translatef(1, 0, 0);
    gl.Scalef(2, 2, 2);
    gl.GetFloatv(GL_MODELVIEW_MATRIX, v); SAME(v[0], 2); SAME(v[12], 1);
    gl.Lightfv(GL_LIGHT1, GL_POSITION, at);
    gl.GetLightfv(GL_LIGHT1, GL_POSITION, v); SAME(v[0], 3); SAME(v[2], 6);
    gl.TexGenfv(GL_S, GL_EYE_PLANE, plane);
    gl.GetTexGenfv(GL_S, GL_EYE_PLANE, v); SAME(v[0], 0.5); SAME(v[3], 1.5);
    const double cut[4] = {0, 1, 0, 1};
    gl.ClipPlane(GL_CLIP_PLANE0, cut);
    gl.GetClipPlane(GL_CLIP_PLANE0, d); SAME(d[1], 0.5); SAME(d[3], 1);
    gl.PushMatrix();
    gl.GetIntegerv(GL_MODELVIEW_STACK_DEPTH, i); SAME(i[0], 2);
    gl.PopMatrix();
    SAME(gl.GetError(), 0);
    gl.PopMatrix();
    SAME(gl.GetError(), GL_STACK_UNDERFLOW);
    gl.Color4f(0.25f, 0.5f, 0.75f, 1);
    gl.GetFloatv(GL_CURRENT_COLOR, v); SAME(v[1], 0.5);
    gl.Begin(GL_POINTS);
    gl.Enable(GL_BLEND);
    gl.End();
    SAME(gl.GetError(), GL_INVALID_OPERATION);
    SAME(gl.IsEnabled(GL_BLEND), 0);
    gl.End();
    SAME(gl.GetError(), GL_INVALID_OPERATION);
    gl.GetTexEnviv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, i); SAME(i[0], GL_MODULATE);
    gl.VertexPointer(3, GL_FLOAT, 12, at);
    void *held = NULL;
    gl.GetPointerv(GL_VERTEX_ARRAY_POINTER, &held); SAME(held == at, 1);
    gl.GetIntegerv(GL_VERTEX_ARRAY_STRIDE, i); SAME(i[0], 12);
    gl.LoadIdentity();
    gl.Color3f(bad ? 1 : 0, bad ? 0 : 1, 0);
    gl.Rectf(-1, -1, 1, 1);
}

// (`stage` 1: needs a geometry stage for its lines; 2: Metal's alone. Elsewhere it is drawn and not compared.)
typedef struct { const char *name; void (*draw)(void); int tolerance; int edges; int stage; } Scene;
// `stage`: drawn by the geometry stage of lines, which host Vulkan does without: drawn there, not compared.
// `edges`: flat lines are drawn from their other end where the target takes flat colors from the first vertex, which leaves out the other
// end's pixel where two of a strip's lines meet; points sized by the distance may round to another pixel at a side.
// Display lists of both: what a list takes from its caller and leaves it, lists of lists, and glCallLists' types.
static void list_quad(float x, float y) {
    gl.Begin(GL_QUADS);
    gl.Vertex2f(x, y); gl.Vertex2f(x + 0.3f, y); gl.Vertex2f(x + 0.3f, y + 0.3f); gl.Vertex2f(x, y + 0.3f);
    gl.End();
}

static void scene_lists(void) {
    const GLuint n = gl.GenLists(20);
    EXPECT(n && gl.IsList(n) && gl.IsList(n + 19) && !gl.IsList(n + 20) && !gl.IsList(0));
    // The caller's color, then the list's own, which stays current after it.
    gl.NewList(n, GL_COMPILE);
    list_quad(-0.95f, -0.95f);
    gl.Color3f(1, 0, 0);
    list_quad(-0.6f, -0.95f);
    list_quad(-0.25f, -0.95f);
    gl.Color3f(0, 0.5f, 1);
    gl.EndList();
    gl.Color3f(0, 1, 0);
    gl.CallList(n);
    list_quad(0.1f, -0.95f);
    // An attribute first given in the middle of a primitive: the vertices before it have the caller's.
    gl.NewList(n + 1, GL_COMPILE);
    gl.Begin(GL_TRIANGLES);
    gl.Vertex2f(0.45f, -0.95f); gl.Vertex2f(0.95f, -0.95f);
    gl.Color4f(1, 1, 0, 0.5f);
    gl.Vertex2f(0.45f, -0.65f);
    gl.Vertex3f(0.95f, -0.95f, 0.1f); gl.Vertex2f(0.95f, -0.65f);
    gl.Color3f(1, 0, 1);
    gl.Vertex2f(0.45f, -0.65f);
    gl.End();
    gl.EndList();
    gl.Color3f(0, 1, 1);
    gl.CallList(n + 1);
    // Every primitive one after another, their colors a vertex's.
    gl.NewList(n + 2, GL_COMPILE);
    for (int mode = GL_POINTS; mode <= GL_POLYGON; mode++) {
        gl.Begin(mode);
        for (int k = 0; k < 7; k++) {
            const float a = k * 0.85f, x = -0.85f + 0.19f * mode;
            vertex_colors(k + mode);
            if (mode == GL_TRIANGLE_FAN || mode == GL_POLYGON) gl.Vertex2f(x + 0.08f * cosf(a), -0.4f + 0.12f * sinf(a));
            else gl.Vertex2f(x + (k & 1 ? 0.07f : -0.07f), -0.52f + 0.04f * k);
        }
        gl.End();
    }
    gl.EndList();
    gl.PointSize(3);
    gl.CallList(n + 2);
    // The same flat, lower down the screen: each primitive's color its last vertex's (a polygon's its first).
    gl.PushMatrix();
    gl.Translatef(0, 0.32f, 0);
    gl.ShadeModel(GL_FLAT);
    gl.CallList(n + 2);
    gl.ShadeModel(GL_SMOOTH);
    gl.PopMatrix();
    // Glyphs: each a quadrilateral and a step to the right, named by every type.
    for (int k = 0; k < 4; k++) {
        gl.NewList(n + 4 + k, GL_COMPILE);
        vertex_colors(k);
        gl.Begin(GL_QUADS);
        gl.Vertex2f(0, 0); gl.Vertex2f(0.03f, 0); gl.Vertex2f(0.03f, 0.04f + 0.015f * k); gl.Vertex2f(0, 0.04f + 0.015f * k);
        gl.End();
        gl.Translatef(0.04f, 0, 0);
        gl.EndList();
    }
    static const GLubyte bytes[4] = {0, 1, 2, 3}, two[8] = {0, 3, 0, 2, 0, 1, 0, 0}, three[6] = {0, 0, 1, 0, 0, 2}, four[8] = {0, 0, 0, 3, 0, 0, 0, 0};
    static const GLbyte back[3] = {-1, -2, 0};
    static const GLushort shorts[3] = {2, 1, 0};
    static const GLuint ints[3] = {3, 1, 3};
    static const GLfloat floats[3] = {0.9f, 1.5f, 3.99f};
    gl.PushMatrix();
    gl.Translatef(-0.95f, 0.15f, 0);
    gl.ListBase(n + 4);
    gl.CallLists(4, GL_UNSIGNED_BYTE, bytes);
    gl.CallLists(4, GL_2_BYTES, two);
    gl.CallLists(2, GL_3_BYTES, three);
    gl.CallLists(2, GL_4_BYTES, four);
    gl.CallLists(3, GL_UNSIGNED_SHORT, shorts);
    gl.CallLists(3, GL_UNSIGNED_INT, ints);
    gl.CallLists(3, GL_FLOAT, floats);
    gl.ListBase(n + 6);
    gl.CallLists(3, GL_BYTE, back);
    // A list of those, its base its own.
    gl.NewList(n + 8, GL_COMPILE);
    gl.ListBase(n + 4);
    gl.CallLists(4, GL_UNSIGNED_BYTE, bytes);
    gl.CallList(n + 5);
    list_quad(0.05f, 0);
    gl.EndList();
    gl.CallList(n + 8);
    gl.PopMatrix();
    // Vertices of a primitive the caller begins; and a list that names itself in its caller's state.
    gl.NewList(n + 9, GL_COMPILE);
    gl.Color3f(1, 0.5f, 0);
    gl.Vertex2f(-0.9f, 0.5f);
    gl.Vertex2f(-0.6f, 0.5f);
    gl.EndList();
    gl.Begin(GL_TRIANGLES);
    gl.CallList(n + 9);
    gl.Vertex2f(-0.75f, 0.8f);
    gl.End();
    // State, matrices and a list made again while another names it.
    gl.NewList(n + 10, GL_COMPILE);
    gl.Rectf(0, 0, 0.2f, 0.2f);
    gl.EndList();
    gl.NewList(n + 11, GL_COMPILE);
    gl.PushMatrix();
    gl.Translatef(-0.4f, 0.5f, 0);
    gl.CallList(n + 10);
    gl.Rotatef(20, 0, 0, 1);
    gl.Color4f(0, 0, 1, 0.5f);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gl.Rectf(0.05f, 0.05f, 0.35f, 0.3f);
    gl.Disable(GL_BLEND);
    gl.PopMatrix();
    gl.EndList();
    gl.CallList(n + 11);
    gl.NewList(n + 10, GL_COMPILE);
    gl.Color3f(0.3f, 0.9f, 0.3f);
    gl.Rectf(0, 0, 0.1f, 0.25f);
    gl.EndList();
    gl.Translatef(0.5f, 0, 0);
    gl.CallList(n + 11);
    // Materials within a primitive, lit.
    gl.LoadIdentity();
    gl.NewList(n + 12, GL_COMPILE);
    static const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1};
    gl.Normal3f(0, 0, 1);
    gl.Begin(GL_QUADS);
    gl.Materialfv(GL_FRONT, GL_DIFFUSE, red);
    gl.Vertex2f(0.5f, 0.5f); gl.Vertex2f(0.9f, 0.5f);
    gl.Materialfv(GL_FRONT, GL_DIFFUSE, green);
    gl.Vertex2f(0.9f, 0.9f); gl.Vertex2f(0.5f, 0.9f);
    gl.End();
    gl.EndList();
    gl.Enable(GL_LIGHTING);
    gl.Enable(GL_LIGHT0);
    gl.CallList(n + 12);
    gl.Disable(GL_LIGHTING);
    // Deleted, they are called without an effect.
    gl.DeleteLists(n, 20);
    EXPECT(!gl.IsList(n + 3));
    gl.CallList(n);
}

// Every state glPushAttrib and glPushClientAttrib save, set one of two ways.
static GLuint state_textures[2], state_buffers[2];
static void set_state(int way) {
    gl.MapGrid1f(1 + way, 0, 1); gl.MapGrid2f(2 + way, 0, 1.0f + way, 3 + way, -1.0f * way, 2); gl.ClearAccum(0.5f * way, 0.25f, -0.5f * way, 2);
    if (way) { gl.Enable(GL_AUTO_NORMAL); gl.Enable(GL_MAP1_VERTEX_3); gl.Enable(GL_MAP2_COLOR_4); } else { gl.Disable(GL_AUTO_NORMAL); gl.Disable(GL_MAP1_VERTEX_3); gl.Disable(GL_MAP2_COLOR_4); }
    static const GLenum caps[] = {GL_BLEND, GL_DITHER, GL_COLOR_LOGIC_OP, GL_ALPHA_TEST, GL_DEPTH_TEST, GL_STENCIL_TEST, GL_SCISSOR_TEST, GL_LINE_SMOOTH, GL_CULL_FACE,
        GL_POLYGON_SMOOTH, GL_POLYGON_OFFSET_FILL, GL_POLYGON_OFFSET_LINE, GL_POLYGON_OFFSET_POINT, GL_POINT_SMOOTH, GL_POINT_SPRITE, GL_MULTISAMPLE, GL_SAMPLE_ALPHA_TO_COVERAGE,
        GL_SAMPLE_ALPHA_TO_ONE, GL_SAMPLE_COVERAGE, GL_NORMALIZE, GL_RESCALE_NORMAL, GL_CLIP_PLANE0, GL_CLIP_PLANE0 + 3, GL_FOG, GL_COLOR_SUM, GL_LIGHTING, GL_LIGHT0, GL_LIGHT0 + 5};
    const float a = way ? 0.75f : 0.25f, b = way ? 0.125f : 0.5f;
    const float v[4] = {a, b, 0.5f, 1};
    for (unsigned k = 0; k < sizeof caps / sizeof *caps; k++) if ((k + (unsigned)way) & 1) gl.Enable(caps[k]); else gl.Disable(caps[k]);
    gl.BlendFuncSeparate(way ? GL_ONE : GL_SRC_ALPHA, way ? GL_ZERO : GL_ONE_MINUS_SRC_ALPHA, GL_ONE, way ? GL_ONE : GL_ZERO);
    gl.BlendEquation(way ? GL_FUNC_SUBTRACT : GL_FUNC_ADD);
    gl.BlendColor(a, b, 0, 1);
    gl.ClearColor(b, a, 0, 1);
    gl.ColorMask(way != 0, 1, way == 0, 1);
    gl.LogicOp(way ? GL_XOR : GL_AND);
    gl.AlphaFunc(way ? GL_LESS : GL_GREATER, a);
    gl.DrawBuffer(way ? GL_NONE : GL_COLOR_ATTACHMENT0);
    gl.ReadBuffer(way ? GL_NONE : GL_COLOR_ATTACHMENT0);
    gl.DepthFunc(way ? GL_GREATER : GL_LEQUAL); gl.DepthMask(way == 0); gl.ClearDepth(a);
    gl.StencilFunc(way ? GL_EQUAL : GL_NOTEQUAL, 3 + way, 0xf0u >> way); gl.StencilOp(way ? GL_INCR : GL_ZERO, GL_KEEP, way ? GL_DECR : GL_INVERT); gl.StencilMask(0x55u << way);
    gl.ClearStencil(way + 7);
    gl.Scissor(way, 2, 60 + way, 64); gl.Viewport(way, way, 100 + way, 90); gl.DepthRange(way * 0.25, 1 - way * 0.25);
    gl.LineWidth(1 + (float)way); gl.PointSize(2 + (float)way);
    gl.PointParameterf(GL_POINT_SIZE_MIN, a); gl.PointParameterf(GL_POINT_SIZE_MAX, 10 + a); gl.PointParameterf(GL_POINT_FADE_THRESHOLD_SIZE, b); gl.PointParameterfv(GL_POINT_DISTANCE_ATTENUATION, v);
    gl.CullFace(way ? GL_FRONT : GL_BACK); gl.FrontFace(way ? GL_CW : GL_CCW); gl.PolygonMode(GL_FRONT_AND_BACK, way ? GL_LINE : GL_FILL); gl.PolygonOffset(a, b);
    gl.SampleCoverage(a, way != 0);
    gl.Hint(GL_FOG_HINT, way ? GL_NICEST : GL_FASTEST); gl.Hint(GL_PERSPECTIVE_CORRECTION_HINT, way ? GL_NICEST : GL_FASTEST); gl.Hint(GL_LINE_SMOOTH_HINT, way ? GL_NICEST : GL_FASTEST);
    gl.ListBase(40 + (GLuint)way);
    gl.Color4f(a, b, 0.5f, 1); gl.SecondaryColor3f(b, a, 0); gl.Normal3f(a, b, 1); gl.FogCoordf(a); gl.EdgeFlag(way != 0); gl.Indexi(way + 5); gl.VertexAttrib4f(5, a, b, 0, 1);
    gl.MatrixMode(GL_MODELVIEW); gl.LoadIdentity();
    const double plane[4] = {a, b, 1, 0};
    gl.ClipPlane(GL_CLIP_PLANE0 + 3, plane);
    gl.Fogf(GL_FOG_DENSITY, a); gl.Fogf(GL_FOG_START, b); gl.Fogf(GL_FOG_END, 5 + a); gl.Fogi(GL_FOG_MODE, way ? GL_LINEAR : GL_EXP2); gl.Fogfv(GL_FOG_COLOR, v);
    gl.Fogi(GL_FOG_COORDINATE_SOURCE, way ? GL_FOG_COORDINATE : GL_FRAGMENT_DEPTH);
    gl.ShadeModel(way ? GL_FLAT : GL_SMOOTH);
    gl.Disable(GL_COLOR_MATERIAL);
    gl.ColorMaterial(way ? GL_BACK : GL_FRONT, way ? GL_SPECULAR : GL_AMBIENT);
    gl.Materialfv(GL_FRONT, GL_DIFFUSE, v); gl.Materialfv(GL_BACK, GL_EMISSION, v); gl.Materialf(GL_FRONT, GL_SHININESS, 10 * a);
    gl.Lightfv(GL_LIGHT0, GL_DIFFUSE, v); gl.Lightfv(GL_LIGHT0 + 5, GL_POSITION, v); gl.Lightf(GL_LIGHT0 + 2, GL_SPOT_CUTOFF, 40 * a);
    gl.LightModelfv(GL_LIGHT_MODEL_AMBIENT, v); gl.LightModeli(GL_LIGHT_MODEL_TWO_SIDE, way); gl.LightModeli(GL_LIGHT_MODEL_COLOR_CONTROL, way ? GL_SEPARATE_SPECULAR_COLOR : GL_SINGLE_COLOR);
    for (int unit = 0; unit < 3; unit += 2) {
        gl.ActiveTexture(GL_TEXTURE0 + (GLenum)unit);
        gl.BindTexture(GL_TEXTURE_2D, unit ? 0 : state_textures[way]);
        // (Of the texture bound: its own two ways, then set another in the second.)
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, way ? GL_LINEAR : GL_NEAREST); gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, way ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        if (way && !unit) { gl.BindTexture(GL_TEXTURE_2D, state_textures[0]); gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); gl.BindTexture(GL_TEXTURE_2D, state_textures[1]); }
        if (!way && !unit) gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        if (way) { gl.Enable(GL_TEXTURE_2D); gl.Disable(GL_TEXTURE_1D); gl.Enable(GL_TEXTURE_GEN_S); } else { gl.Disable(GL_TEXTURE_2D); gl.Enable(GL_TEXTURE_1D); gl.Disable(GL_TEXTURE_GEN_S); }
        gl.TexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, way ? GL_DECAL : GL_COMBINE); gl.TexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, v); gl.TexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_RGB, way ? GL_CONSTANT : GL_PREVIOUS);
        gl.TexEnvi(GL_POINT_SPRITE, GL_COORD_REPLACE, way); gl.TexEnvf(GL_TEXTURE_FILTER_CONTROL, GL_TEXTURE_LOD_BIAS, a);
        gl.TexGeni(GL_S, GL_TEXTURE_GEN_MODE, way ? GL_SPHERE_MAP : GL_OBJECT_LINEAR); gl.TexGenfv(GL_T, GL_OBJECT_PLANE, v);
        gl.MultiTexCoord4f(GL_TEXTURE0 + (GLenum)unit, a, b, 0, 1);
    }
    if (way) gl.ActiveTexture(GL_TEXTURE0 + 1);
    gl.MatrixMode(way ? GL_PROJECTION : GL_TEXTURE);
    // The client's.
    static const GLenum counts[] = {GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_IMAGE_HEIGHT, GL_UNPACK_SWAP_BYTES, GL_PACK_LSB_FIRST};
    for (unsigned k = 0; k < sizeof counts / sizeof *counts; k++) gl.PixelStorei(counts[k], way);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1 << way); gl.PixelStorei(GL_PACK_ALIGNMENT, 2 << way);
    gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, way ? state_buffers[0] : 0);
    gl.BindBuffer(GL_ARRAY_BUFFER, state_buffers[way]);
    gl.VertexPointer(2 + way, GL_FLOAT, 12 + 4 * way, (void *)(size_t)(16 + way * 4)); gl.VertexAttribPointer(4, 2 + way, GL_FLOAT, 0, 24, (void *)(size_t)(8 * way));
    if (way) { gl.EnableClientState(GL_VERTEX_ARRAY); gl.EnableVertexAttribArray(4); gl.EnableClientState(GL_NORMAL_ARRAY); } else { gl.DisableClientState(GL_VERTEX_ARRAY); gl.DisableVertexAttribArray(4); gl.DisableClientState(GL_NORMAL_ARRAY); }
    gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, state_buffers[1 - way]);
    gl.ClientActiveTexture(GL_TEXTURE0 + (GLenum)way);
    gl.TexCoordPointer(1 + way, GL_FLOAT, 8, (void *)(size_t)4);
}

typedef struct { char name[72]; float value; } StateValue;
// (Not the stencil reference, which Apple clamps to the bits this framebuffer has, none; nor the draw and read buffers, which it does not
// restore for a framebuffer object though GL's tables have them: compat_state.c checks them.)
static int read_state(StateValue *out) {
    int n = 0;
    float v[16];
#define PUT(count, ...) for (int j_ = 0; j_ < (count); j_++) { char t_[64]; snprintf(t_, sizeof t_, __VA_ARGS__); snprintf(out[n].name, sizeof out[n].name, "%s[%d]", t_, j_); out[n++].value = v[j_]; }
#define READ(name, count) do { memset(v, 0, sizeof v); gl.GetFloatv(name, v); PUT(count, "%s", #name) } while (0)
#define IS(cap) do { v[0] = gl.IsEnabled(cap); PUT(1, "%s", #cap) } while (0)
    IS(GL_BLEND); IS(GL_DITHER); IS(GL_COLOR_LOGIC_OP); IS(GL_ALPHA_TEST); IS(GL_DEPTH_TEST); IS(GL_STENCIL_TEST); IS(GL_SCISSOR_TEST); IS(GL_LINE_SMOOTH); IS(GL_CULL_FACE);
    IS(GL_POLYGON_SMOOTH); IS(GL_POLYGON_OFFSET_FILL); IS(GL_POLYGON_OFFSET_LINE); IS(GL_POLYGON_OFFSET_POINT); IS(GL_POINT_SMOOTH); IS(GL_POINT_SPRITE); IS(GL_MULTISAMPLE);
    IS(GL_SAMPLE_ALPHA_TO_COVERAGE); IS(GL_SAMPLE_ALPHA_TO_ONE); IS(GL_SAMPLE_COVERAGE); IS(GL_NORMALIZE); IS(GL_RESCALE_NORMAL); IS(GL_CLIP_PLANE0); IS(GL_CLIP_PLANE0 + 3); IS(GL_FOG);
    IS(GL_COLOR_SUM); IS(GL_LIGHTING); IS(GL_LIGHT0); IS(GL_LIGHT0 + 5);
    READ(GL_BLEND_SRC_RGB, 1); READ(GL_BLEND_DST_RGB, 1); READ(GL_BLEND_DST_ALPHA, 1); READ(GL_BLEND_EQUATION_RGB, 1); READ(GL_BLEND_COLOR, 4); READ(GL_COLOR_CLEAR_VALUE, 4); READ(GL_COLOR_WRITEMASK, 4);
    READ(GL_LOGIC_OP_MODE, 1); READ(GL_ALPHA_TEST_FUNC, 1); READ(GL_ALPHA_TEST_REF, 1); READ(GL_DEPTH_FUNC, 1); READ(GL_DEPTH_WRITEMASK, 1);
    READ(GL_DEPTH_CLEAR_VALUE, 1); READ(GL_STENCIL_FUNC, 1); READ(GL_STENCIL_VALUE_MASK, 1); READ(GL_STENCIL_FAIL, 1); READ(GL_STENCIL_PASS_DEPTH_PASS, 1);
    READ(GL_STENCIL_WRITEMASK, 1); READ(GL_STENCIL_CLEAR_VALUE, 1); READ(GL_STENCIL_BACK_FUNC, 1); READ(GL_SCISSOR_BOX, 4); READ(GL_VIEWPORT, 4); READ(GL_DEPTH_RANGE, 2); READ(GL_LINE_WIDTH, 1);
    READ(GL_POINT_SIZE, 1); READ(GL_POINT_SIZE_MIN, 1); READ(GL_POINT_SIZE_MAX, 1); READ(GL_POINT_FADE_THRESHOLD_SIZE, 1); READ(GL_POINT_DISTANCE_ATTENUATION, 3); READ(GL_CULL_FACE_MODE, 1); READ(GL_FRONT_FACE, 1);
    READ(GL_POLYGON_MODE, 2); READ(GL_POLYGON_OFFSET_FACTOR, 1); READ(GL_POLYGON_OFFSET_UNITS, 1); READ(GL_SAMPLE_COVERAGE_VALUE, 1); READ(GL_SAMPLE_COVERAGE_INVERT, 1); READ(GL_FOG_HINT, 1);
    READ(GL_PERSPECTIVE_CORRECTION_HINT, 1); READ(GL_LINE_SMOOTH_HINT, 1); READ(GL_LIST_BASE, 1); READ(GL_CURRENT_COLOR, 4); READ(GL_CURRENT_SECONDARY_COLOR, 3); READ(GL_CURRENT_NORMAL, 3);
    READ(GL_CURRENT_FOG_COORDINATE, 1); READ(GL_EDGE_FLAG, 1); READ(GL_CURRENT_INDEX, 1); READ(GL_MATRIX_MODE, 1); READ(GL_FOG_DENSITY, 1); READ(GL_FOG_START, 1); READ(GL_FOG_END, 1); READ(GL_FOG_MODE, 1);
    READ(GL_FOG_COLOR, 4); READ(GL_FOG_COORDINATE_SOURCE, 1); READ(GL_SHADE_MODEL, 1); READ(GL_COLOR_MATERIAL_FACE, 1); READ(GL_COLOR_MATERIAL_PARAMETER, 1); READ(GL_LIGHT_MODEL_AMBIENT, 4);
    READ(GL_MAP1_GRID_SEGMENTS, 1); READ(GL_MAP2_GRID_SEGMENTS, 2); READ(GL_MAP2_GRID_DOMAIN, 4); READ(GL_ACCUM_CLEAR_VALUE, 4); IS(GL_AUTO_NORMAL); IS(GL_MAP1_VERTEX_3); IS(GL_MAP2_COLOR_4);
    READ(GL_LIGHT_MODEL_TWO_SIDE, 1); READ(GL_LIGHT_MODEL_COLOR_CONTROL, 1); READ(GL_ACTIVE_TEXTURE, 1); READ(GL_CLIENT_ACTIVE_TEXTURE, 1); READ(GL_ATTRIB_STACK_DEPTH, 1); READ(GL_CLIENT_ATTRIB_STACK_DEPTH, 1);
    READ(GL_PACK_ROW_LENGTH, 1); READ(GL_PACK_SKIP_ROWS, 1); READ(GL_PACK_SKIP_PIXELS, 1); READ(GL_UNPACK_ROW_LENGTH, 1); READ(GL_UNPACK_SKIP_ROWS, 1); READ(GL_UNPACK_SKIP_PIXELS, 1);
    READ(GL_UNPACK_IMAGE_HEIGHT, 1); READ(GL_UNPACK_SWAP_BYTES, 1); READ(GL_PACK_LSB_FIRST, 1); READ(GL_UNPACK_ALIGNMENT, 1); READ(GL_PACK_ALIGNMENT, 1);
    GLint name = 0;
#define BUFFER(pname) do { gl.GetIntegerv(pname, &name); v[0] = name == 0 ? 0 : name == (GLint)state_buffers[0] ? 1 : name == (GLint)state_buffers[1] ? 2 : -1; PUT(1, "%s", #pname) } while (0)
    BUFFER(GL_PIXEL_UNPACK_BUFFER_BINDING); BUFFER(GL_ARRAY_BUFFER_BINDING); BUFFER(GL_ELEMENT_ARRAY_BUFFER_BINDING); BUFFER(GL_VERTEX_ARRAY_BUFFER_BINDING);
    IS(GL_VERTEX_ARRAY); IS(GL_NORMAL_ARRAY); READ(GL_VERTEX_ARRAY_SIZE, 1); READ(GL_VERTEX_ARRAY_STRIDE, 1);
    void *at = NULL; gl.GetPointerv(GL_VERTEX_ARRAY_POINTER, &at); v[0] = (float)(size_t)at; PUT(1, "vertex pointer")
    gl.GetVertexAttribfv(4, GL_VERTEX_ATTRIB_ARRAY_ENABLED, v); PUT(1, "attribute 4 enabled")
    gl.GetVertexAttribfv(4, GL_VERTEX_ATTRIB_ARRAY_SIZE, v); PUT(1, "attribute 4 size")
    gl.GetVertexAttribfv(5, GL_CURRENT_VERTEX_ATTRIB, v); PUT(4, "attribute 5")
    double d[4]; gl.GetClipPlane(GL_CLIP_PLANE0 + 3, d); for (int k = 0; k < 4; k++) v[k] = (float)d[k]; PUT(4, "plane 3")
    gl.GetMaterialfv(GL_FRONT, GL_DIFFUSE, v); PUT(4, "front diffuse") gl.GetMaterialfv(GL_BACK, GL_EMISSION, v); PUT(4, "back emission") gl.GetMaterialfv(GL_FRONT, GL_SHININESS, v); PUT(1, "shininess")
    gl.GetLightfv(GL_LIGHT0, GL_DIFFUSE, v); PUT(4, "light 0 diffuse") gl.GetLightfv(GL_LIGHT0 + 5, GL_POSITION, v); PUT(4, "light 5 position") gl.GetLightfv(GL_LIGHT0 + 2, GL_SPOT_CUTOFF, v); PUT(1, "light 2 cutoff")
    GLint active; gl.GetIntegerv(GL_ACTIVE_TEXTURE, &active);
    for (int unit = 0; unit < 3; unit += 2) {
        gl.ActiveTexture(GL_TEXTURE0 + (GLenum)unit);
        gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &name); v[0] = name == 0 ? 0 : name == (GLint)state_textures[0] ? 1 : name == (GLint)state_textures[1] ? 2 : -1; PUT(1, "unit %d texture", unit)
        static const GLenum caps[] = {GL_TEXTURE_1D, GL_TEXTURE_2D, GL_TEXTURE_GEN_S};
        for (int k = 0; k < 3; k++) { v[0] = gl.IsEnabled(caps[k]); PUT(1, "unit %d enable %d", unit, k) }
        gl.GetTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, v); PUT(1, "unit %d mode", unit) gl.GetTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, v); PUT(4, "unit %d color", unit)
        gl.GetTexEnvfv(GL_TEXTURE_ENV, GL_SOURCE0_RGB, v); PUT(1, "unit %d source", unit) gl.GetTexEnvfv(GL_POINT_SPRITE, GL_COORD_REPLACE, v); PUT(1, "unit %d replaces", unit)
        gl.GetTexEnvfv(GL_TEXTURE_FILTER_CONTROL, GL_TEXTURE_LOD_BIAS, v); PUT(1, "unit %d bias", unit)
        gl.GetTexGenfv(GL_S, GL_TEXTURE_GEN_MODE, v); PUT(1, "unit %d generation", unit) gl.GetTexGenfv(GL_T, GL_OBJECT_PLANE, v); PUT(4, "unit %d plane", unit)
        gl.GetFloatv(GL_CURRENT_TEXTURE_COORDS, v); PUT(4, "unit %d coordinates", unit)
        for (int k = 0; k < 3; k++) {
            GLint held; gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &held);
            if (k < 2) gl.BindTexture(GL_TEXTURE_2D, state_textures[k]); else gl.BindTexture(GL_TEXTURE_2D, 0);
            gl.GetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, v); PUT(1, "unit %d texture %d min", unit, k) gl.GetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, v); PUT(1, "unit %d texture %d mag", unit, k)
            gl.GetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, v); PUT(1, "unit %d texture %d wrap", unit, k)
            gl.BindTexture(GL_TEXTURE_2D, (GLuint)held);
        }
    }
    gl.ActiveTexture((GLenum)active);
    return n;
}

// What each group alone, and all, restore, read back: the same as Apple's.
static void scene_groups(void) {
    static StateValue values[2][26][400];
    int bad = 0;
    GLint before; gl.GetIntegerv(GL_TEXTURE_BINDING_2D, &before);
    gl.GenTextures(2, state_textures); gl.GenBuffers(2, state_buffers);
    for (int k = 0; k < 2; k++) { gl.BindBuffer(GL_ARRAY_BUFFER, state_buffers[k]); gl.BufferData(GL_ARRAY_BUFFER, 256, NULL, GL_STATIC_DRAW); }
    for (int group = 0; group < 26; group++) {
        const GLbitfield mask = group == 20 ? GL_MULTISAMPLE_BIT : group < 20 ? 1u << group : group == 21 ? GL_ALL_ATTRIB_BITS : 0;
        const GLbitfield client = group == 22 ? GL_CLIENT_PIXEL_STORE_BIT : group == 23 ? GL_CLIENT_VERTEX_ARRAY_BIT : group == 24 ? GL_CLIENT_ALL_ATTRIB_BITS : 0;
        set_state(0);
        gl.PushAttrib(mask); gl.PushClientAttrib(client);
        set_state(1);
        gl.PopClientAttrib(); gl.PopAttrib();
        const int n = read_state(values[tezhip][group]);
        EXPECT(n <= 400);
        const GLenum error = gl.GetError();
        if (error) { fprintf(stderr, "%s: group %d: GL error 0x%x\n", tezhip ? "tezhip" : "apple", group, error); bad++; }
        for (int k = 0; tezhip && k < n; k++)
            if (fabsf(values[0][group][k].value - values[1][group][k].value) > 1e-4f) { bad++; fprintf(stderr, "group %d (0x%x, client 0x%x): %s is %g, Apple's %g\n", group, mask, client, values[1][group][k].name, values[1][group][k].value, values[0][group][k].value); }
    }
    // Everything as it began, to draw the outcome.
    gl.UseProgram(0);
    gl.Disable(GL_SCISSOR_TEST); gl.Disable(GL_STENCIL_TEST); gl.Disable(GL_DEPTH_TEST); gl.Disable(GL_BLEND); gl.Disable(GL_ALPHA_TEST); gl.Disable(GL_CULL_FACE); gl.Disable(GL_LIGHTING); gl.Disable(GL_FOG);
    gl.Disable(GL_CLIP_PLANE0); gl.Disable(GL_CLIP_PLANE0 + 3); gl.Disable(GL_COLOR_LOGIC_OP); gl.Disable(GL_SAMPLE_COVERAGE); gl.Disable(GL_COLOR_SUM);
    for (int unit = 0; unit < 3; unit++) { gl.ActiveTexture(GL_TEXTURE0 + (GLenum)unit); gl.Disable(GL_TEXTURE_2D); gl.Disable(GL_TEXTURE_1D); }
    gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL); gl.DrawBuffer(GL_COLOR_ATTACHMENT0); gl.ReadBuffer(GL_COLOR_ATTACHMENT0); gl.ColorMask(1, 1, 1, 1); gl.Viewport(0, 0, SIZE, SIZE);
    gl.PixelStorei(GL_PACK_ROW_LENGTH, 0); gl.PixelStorei(GL_PACK_SKIP_ROWS, 0); gl.PixelStorei(GL_PACK_SKIP_PIXELS, 0);
    gl.MatrixMode(GL_PROJECTION); gl.LoadIdentity(); gl.MatrixMode(GL_MODELVIEW); gl.LoadIdentity();
    gl.DisableVertexAttribArray(4);
    gl.Color3f(bad ? 1 : 0, bad ? 0 : 1, 0);
    gl.Rectf(-1, -1, 1, 1);
}

// Pushes around what is drawn, each group's change seen by a draw within and its restoring by one after.
static void group_quad(int k, int row) {
    const float x = -0.95f + 0.19f * (float)(k % 10), y = -0.95f + 0.19f * (float)(row + 5 * (k / 10));
    gl.Begin(GL_QUADS);
    gl.TexCoord2f(0, 0); gl.Vertex3f(x, y, 0.2f); gl.TexCoord2f(1.5f, 0); gl.Vertex3f(x + 0.16f, y, 0.2f);
    gl.TexCoord2f(1.5f, 1.5f); gl.Vertex3f(x + 0.16f, y + 0.16f, 0.2f); gl.TexCoord2f(0, 1.5f); gl.Vertex3f(x, y + 0.16f, 0.2f);
    gl.End();
}

static void scene_attributes(void) {
    static const unsigned char texels[2][16] = {{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255}, {40, 40, 40, 255, 255, 128, 0, 255, 0, 128, 255, 255, 90, 90, 90, 255}};
    static const float high[4] = {0.2f, 0.9f, 0.3f, 1}, low[4] = {0.8f, 0.2f, 0.7f, 1}, light[4] = {0, 0, 1, 0};
    GLuint t[2];
    gl.GenTextures(2, t);
    for (int k = 0; k < 2; k++) {
        gl.BindTexture(GL_TEXTURE_2D, t[k]);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels[k]);
    }
    gl.BindTexture(GL_TEXTURE_2D, t[0]);
    gl.Normal3f(0, 0, 1);
    gl.Lightfv(GL_LIGHT0, GL_POSITION, light);
    gl.Enable(GL_LIGHT0);
    gl.Color3f(1, 0.6f, 0.2f);
    for (int k = 0; k < 20; k++) {
        gl.PushAttrib(k & 1 ? GL_ALL_ATTRIB_BITS : (GLbitfield[]){GL_CURRENT_BIT, GL_ENABLE_BIT, GL_TEXTURE_BIT, GL_LIGHTING_BIT | GL_ENABLE_BIT, GL_COLOR_BUFFER_BIT | GL_ENABLE_BIT, GL_FOG_BIT, GL_SCISSOR_BIT,
            GL_DEPTH_BUFFER_BIT, GL_VIEWPORT_BIT, GL_CURRENT_BIT | GL_LIGHTING_BIT}[k / 2]);
        switch (k / 2) {
            case 0: gl.Color3f(0, 0.5f, 1); break;
            case 1: gl.Enable(GL_TEXTURE_2D); break;
            case 2: gl.Enable(GL_TEXTURE_2D); gl.BindTexture(GL_TEXTURE_2D, t[1]); gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); gl.TexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE); break;
            case 3: gl.Enable(GL_LIGHTING); gl.Materialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, k & 1 ? high : low); break;
            case 4: gl.Enable(GL_BLEND); gl.BlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ZERO); gl.ColorMask(1, 0, 1, 1); break;
            case 5: gl.Enable(GL_FOG); gl.Fogi(GL_FOG_MODE, GL_LINEAR); gl.Fogf(GL_FOG_END, 0.4f); gl.Fogfv(GL_FOG_COLOR, high); break;
            case 6: gl.Enable(GL_SCISSOR_TEST); gl.Scissor(0, 0, 80, 100); break;
            case 7: gl.Enable(GL_DEPTH_TEST); gl.DepthFunc(GL_GREATER); break;
            case 8: gl.Viewport(8, 8, 100, 100); break;
            default: gl.Enable(GL_LIGHTING); gl.Enable(GL_COLOR_MATERIAL); gl.Color3f(0.1f, 0.7f, 0.9f); break;
        }
        group_quad(k, 0);
        gl.PushAttrib(GL_ALL_ATTRIB_BITS);
        gl.Color3f(1, 1, 1); gl.Disable(GL_TEXTURE_2D); gl.Enable(GL_LIGHTING); gl.Materialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, high); gl.ShadeModel(GL_FLAT);
        group_quad(k, 1);
        gl.PopAttrib();
        group_quad(k, 2);
        gl.PopAttrib();
        group_quad(k, 3);
        // (What was enabled outside its group stays so.)
        gl.Disable(GL_TEXTURE_2D); gl.Disable(GL_LIGHTING); gl.Disable(GL_COLOR_MATERIAL); gl.Disable(GL_FOG); gl.Disable(GL_SCISSOR_TEST); gl.Disable(GL_DEPTH_TEST);
    }
    gl.DeleteTextures(2, t);
}

// Quadrilaterals and polygons filled with lines: their sides alone, whatever they are split into.
static void outline_shape(GLenum mode, int n, float x, float y, float size, int turned) {
    gl.Begin(mode);
    for (int k = 0; k < n; k++) {
        const int v = turned ? n - 1 - k : k;
        gl.Color3f(0.3f + 0.7f * (float)(v % 3 == 0), 0.3f + 0.7f * (float)(v % 3 == 1), 0.3f + 0.7f * (float)(v % 4 == 2));
        gl.Normal3f((float)(v % 3) - 1, 0.5f, 1);
        if (mode == GL_POLYGON) { const float a = 6.2831853f * ((float)v + 0.3f) / (float)n; gl.Vertex2f(x + size * (0.5f + 0.5f * cosf(a)), y + size * (0.5f + 0.5f * sinf(a))); }
        else if (mode == GL_QUADS) gl.Vertex2f(x + size * (float)(v % 4 == 1 || v % 4 == 2) * (v < 4 ? 1 : 0.5f), y + size * (float)(v % 4 >= 2) * (v < 4 ? 0.9f : 0.4f));
        else gl.Vertex2f(x + size * 0.45f * (float)(v / 2), y + size * (0.1f * (float)(v / 2) + 0.7f * (float)(v % 2)));
    }
    gl.End();
}

static void scene_outlines(void) {
    static const float light[4] = {0.3f, 0.2f, 1, 0}, front[4] = {1, 0.6f, 0.1f, 1}, back[4] = {0.1f, 0.6f, 1, 1};
    static const float grid[16][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}, {2, 0}, {3, 0.2f}, {2.9f, 1}, {2, 0.8f}, {0, 2}, {1, 2}, {1, 2.9f}, {0, 2.9f}, {2, 2}, {3, 2}, {3, 3}, {2, 3}};
    static const unsigned short order[20] = {0, 1, 2, 3, 6, 5, 4, 7, 8, 9, 10, 11, 1, 4, 7, 2, 12, 13, 14, 15};
    gl.PolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    for (int way = 0; way < 6; way++) {
        const float x = -0.95f + 0.64f * (float)(way % 3), y = way < 3 ? -0.95f : 0.05f;
        gl.ShadeModel(way == 1 || way == 4 ? GL_FLAT : GL_SMOOTH);
        if (way == 2 || way == 3) { gl.Enable(GL_CULL_FACE); gl.CullFace(way == 2 ? GL_BACK : GL_FRONT); } else gl.Disable(GL_CULL_FACE);
        if (way == 5) {
            gl.Enable(GL_LIGHTING); gl.Enable(GL_LIGHT0); gl.Lightfv(GL_LIGHT0, GL_POSITION, light); gl.LightModeli(GL_LIGHT_MODEL_TWO_SIDE, 1);
            gl.Materialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, front); gl.Materialfv(GL_BACK, GL_AMBIENT_AND_DIFFUSE, back);
        }
        outline_shape(GL_QUADS, 8, x, y, 0.25f, 0); outline_shape(GL_QUADS, 8, x + 0.3f, y, 0.25f, 1);
        outline_shape(GL_QUAD_STRIP, 6, x, y + 0.3f, 0.25f, 0); outline_shape(GL_QUAD_STRIP, 6, x + 0.3f, y + 0.3f, 0.25f, 1);
        outline_shape(GL_POLYGON, 3, x, y + 0.6f, 0.18f, 0); outline_shape(GL_POLYGON, 5, x + 0.2f, y + 0.6f, 0.18f, 1); outline_shape(GL_POLYGON, 9, x + 0.4f, y + 0.6f, 0.18f, 0);
    }
    gl.Disable(GL_LIGHTING);
    gl.Color3f(1, 1, 0.5f);
    gl.MatrixMode(GL_MODELVIEW); gl.PushMatrix();
    gl.EnableClientState(GL_VERTEX_ARRAY); gl.VertexPointer(2, GL_FLOAT, 0, grid);
    gl.Translatef(0.35f, 0.36f, 0); gl.Scalef(0.07f, 0.07f, 1); gl.DrawArrays(GL_QUADS, 4, 12);
    gl.Translatef(4.4f, 0, 0); gl.DrawElements(GL_QUADS, 20, GL_UNSIGNED_SHORT, order);
    // Triangles as they were, and filled ones after the outlines.
    gl.Color3f(1, 0.4f, 1);
    gl.Translatef(-9, 4, 0); gl.DrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, order);
    gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    gl.Translatef(4, 0, 0); gl.DrawArrays(GL_QUADS, 0, 4);
    gl.DisableClientState(GL_VERTEX_ARRAY);
    gl.PopMatrix();
}

// Everything pushed, set otherwise, drawn with and popped: what is drawn next is as if it had not been.
static void disturb(void) {
    gl.PushAttrib(GL_ALL_ATTRIB_BITS); gl.PushClientAttrib(GL_CLIENT_ALL_ATTRIB_BITS);
    gl.MatrixMode(GL_MODELVIEW); gl.PushMatrix();
    gl.GenTextures(2, state_textures); gl.GenBuffers(2, state_buffers);
    for (int k = 0; k < 2; k++) { gl.BindBuffer(GL_ARRAY_BUFFER, state_buffers[k]); gl.BufferData(GL_ARRAY_BUFFER, 256, NULL, GL_STATIC_DRAW); }
    for (int way = 0; way < 2; way++) {
        set_state(way);
        // (Nothing of it is seen: its color is masked.)
        gl.ColorMask(0, 0, 0, 0); gl.DepthMask(0); gl.StencilMask(0);
        gl.Rectf(-1, -1, 1, 1);
    }
    gl.MatrixMode(GL_MODELVIEW); gl.PopMatrix();
    gl.PopClientAttrib(); gl.PopAttrib();
    gl.DeleteTextures(2, state_textures); gl.DeleteBuffers(2, state_buffers);
    EXPECT(gl.GetError() == 0);
}

// A letter of 8 by 12 bits, its rows from the lowest up.
static const GLubyte letters[4][12] = {
    {0x00, 0xc3, 0xc3, 0xc3, 0xc3, 0xff, 0xc3, 0xc3, 0xc3, 0x66, 0x3c, 0x18}, {0x00, 0xfe, 0xc7, 0xc3, 0xc3, 0xc7, 0xfe, 0xc7, 0xc3, 0xc3, 0xc7, 0xfe},
    {0x00, 0x7e, 0xe7, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xe7, 0x7e}, {0x00, 0xa5, 0x5a, 0xa5, 0x5a, 0xa5, 0x5a, 0xa5, 0x5a, 0xa5, 0x5a, 0xa5}};

static void letter(int k) { gl.Bitmap(8, 12, 0, 0, 9, 0, letters[k & 3]); }

static void scene_raster_positions(void) {
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.MatrixMode(GL_PROJECTION);
    gl.Ortho(0, SIZE, 0, SIZE, -1, 1);
    gl.MatrixMode(GL_MODELVIEW);
    // The color is the one of the raster position, not of the bitmap.
    gl.Color3f(1, 0.5f, 0);
    gl.RasterPos2f(3, 3);
    gl.Color3f(0, 1, 0);
    for (int k = 0; k < 4; k++) letter(k);
    gl.RasterPos3f(45.6f, 3.4f, 0.5f); letter(0); gl.Color4f(1, 0, 1, 0.5f); letter(1);
    gl.RasterPos4f(140, 6, 0, 2); letter(2);
    const double at[3] = {100, 5, 0};
    gl.RasterPos3dv(at); letter(3);
    // Moved, scaled, clipped (a position outside draws nothing, though the bitmap would reach the window), then valid again.
    gl.PushMatrix(); gl.Translatef(4, 20, 0); gl.Scalef(2, 1, 1); gl.RasterPos2i(0, 0); letter(0); gl.RasterPos2i(10, 0); letter(1); gl.PopMatrix();
    gl.RasterPos2f(-2, 20); letter(2); letter(2);
    gl.RasterPos2f(60, 20); letter(3);
    const double plane[4] = {1, 0, 0, -50};
    gl.ClipPlane(GL_CLIP_PLANE0, plane); gl.Enable(GL_CLIP_PLANE0);
    gl.RasterPos2f(40, 20); letter(0); gl.RasterPos2f(80, 20); letter(0);
    gl.Disable(GL_CLIP_PLANE0);
    // Window positions: past the window's sides too.
    gl.Color3f(0.2f, 0.7f, 1);
    gl.WindowPos2f(100.5f, 20.5f); letter(1); gl.WindowPos2i(-4, 36); letter(2); letter(3); gl.WindowPos3f(122, 36, 0.3f); letter(0);
    // Lit: a light near the position, a separate specular color, a spot.
    static const float white[4] = {1, 1, 1, 1}, near[4] = {30, 60, 10, 1}, down[4] = {0, 0, 1, 0}, gray[4] = {0.5f, 0.6f, 0.7f, 1};
    gl.Enable(GL_LIGHTING); gl.Enable(GL_LIGHT0);
    gl.Lightfv(GL_LIGHT0, GL_POSITION, near); gl.Materialfv(GL_FRONT_AND_BACK, GL_SPECULAR, white); gl.Materialf(GL_FRONT_AND_BACK, GL_SHININESS, 8);
    gl.Materialfv(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE, gray);
    gl.Normal3f(0, 0, 1);
    for (int k = 0; k < 6; k++) { gl.RasterPos2f(4 + 20 * k, 52); letter(k); letter(k + 1); }
    gl.LightModeli(GL_LIGHT_MODEL_COLOR_CONTROL, GL_SEPARATE_SPECULAR_COLOR); gl.LightModeli(GL_LIGHT_MODEL_LOCAL_VIEWER, 1);
    gl.Lightf(GL_LIGHT0, GL_LINEAR_ATTENUATION, 0.02f);
    for (int k = 0; k < 6; k++) { gl.RasterPos2f(4 + 20 * k, 66); letter(k); }
    gl.Lightfv(GL_LIGHT0, GL_POSITION, down); gl.Lightf(GL_LIGHT0, GL_LINEAR_ATTENUATION, 0);
    // (Under GL_COLOR_MATERIAL Apple's raster color is black: compat_state.c checks ours.)
    for (int k = 0; k < 6; k++) { const float c[4] = {k & 1, (k >> 1) & 1, 0.5f, 1}; gl.Materialfv(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE, c); gl.Normal3f(0.3f * k, 0, 1); gl.Enable(GL_NORMALIZE); gl.RasterPos2f(4 + 20 * k, 80); letter(k); }
    gl.Disable(GL_LIGHTING); gl.LightModeli(GL_LIGHT_MODEL_COLOR_CONTROL, GL_SINGLE_COLOR);
    // A texture at the position's coordinates, transformed; fog by its distance; the secondary color.
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3);
    gl.Enable(GL_TEXTURE_2D);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.Color3f(1, 1, 1);
    for (int k = 0; k < 6; k++) { gl.TexCoord2f(0.03f + 0.17f * k, 0.3f); gl.RasterPos2f(4 + 20 * k, 94); letter(k); }
    gl.MatrixMode(GL_TEXTURE); gl.Translatef(0.4f, 0.2f, 0); gl.MatrixMode(GL_MODELVIEW);
    for (int k = 0; k < 3; k++) { gl.TexCoord4f(0.06f + 0.34f * k, 0.6f, 0, 2); gl.RasterPos2f(4 + 20 * k, 108); letter(k); }
    gl.Disable(GL_TEXTURE_2D);
    gl.Enable(GL_FOG); gl.Fogi(GL_FOG_MODE, GL_LINEAR); gl.Fogf(GL_FOG_START, 0); gl.Fogf(GL_FOG_END, 1);
    static const float haze[4] = {1, 0, 0, 1};
    gl.Fogfv(GL_FOG_COLOR, haze);
    for (int k = 0; k < 2; k++) { gl.RasterPos3f(64 + 20 * k, 108, -0.3f - 0.4f * k); letter(k); }
    gl.Fogi(GL_FOG_COORD_SRC, GL_FOG_COORD); gl.FogCoordf(0.25f); gl.RasterPos2f(104, 108); letter(2);
    gl.Disable(GL_FOG);
}

static void scene_bitmaps(void) {
    gl.MatrixMode(GL_PROJECTION);
    gl.Ortho(0, SIZE, 0, SIZE, -1, 1);
    gl.MatrixMode(GL_MODELVIEW);
    static GLubyte wide[4 * 64];
    for (int k = 0; k < (int)sizeof wide; k++) wide[k] = (GLubyte)(k * 37 + (k >> 3) * 11);
    // Row lengths, alignments, skipped bits and the order of a byte's bits.
    static const int stores[8][5] = {{4, 0, 0, 0, 0}, {1, 0, 0, 0, 0}, {2, 40, 0, 0, 0}, {1, 32, 3, 5, 0}, {1, 0, 0, 0, 1}, {1, 48, 2, 3, 1}, {8, 0, 1, 9, 0}, {1, 27, 0, 8, 1}};
    for (int k = 0; k < 8; k++) {
        gl.PixelStorei(GL_UNPACK_ALIGNMENT, stores[k][0]); gl.PixelStorei(GL_UNPACK_ROW_LENGTH, stores[k][1]); gl.PixelStorei(GL_UNPACK_SKIP_ROWS, stores[k][2]);
        gl.PixelStorei(GL_UNPACK_SKIP_PIXELS, stores[k][3]); gl.PixelStorei(GL_UNPACK_LSB_FIRST, stores[k][4]);
        vertex_colors(k);
        gl.RasterPos2f(4 + 31 * (k % 4), 4 + 20 * (k / 4));
        gl.Bitmap(21 + k % 3, 13, 0, 0, 0, 0, wide);
    }
    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0); gl.PixelStorei(GL_UNPACK_SKIP_ROWS, 0); gl.PixelStorei(GL_UNPACK_SKIP_PIXELS, 0); gl.PixelStorei(GL_UNPACK_LSB_FIRST, 0);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    // Origins and moves of parts of a pixel, and up; a move alone.
    gl.Color3f(1, 1, 0);
    gl.RasterPos2f(4, 46);
    for (int k = 0; k < 8; k++) gl.Bitmap(8, 12, 0.3f * k, -0.4f * k, 9.6f, 0.7f, letters[k & 3]);
    gl.Bitmap(0, 0, 0, 0, -60, 16, NULL);
    for (int k = 0; k < 5; k++) letter(k);
    // Between them state changes, which are the next one's: blending, a scissor, the color mask, depth, the alpha test, an ordinary draw.
    gl.RasterPos2f(4, 84); letter(0);
    gl.Color4f(0, 1, 1, 0.4f); gl.RasterPos2f(13, 84);
    gl.Enable(GL_BLEND); gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); letter(1); letter(1); gl.Disable(GL_BLEND);
    gl.Enable(GL_SCISSOR_TEST); gl.Scissor(30, 87, 14, 5); letter(1); letter(0); gl.Disable(GL_SCISSOR_TEST);
    gl.ColorMask(1, 0, 1, 1); letter(2); gl.ColorMask(1, 1, 1, 1);
    gl.Enable(GL_ALPHA_TEST); gl.AlphaFunc(GL_GREATER, 0.5f); letter(2); gl.AlphaFunc(GL_LESS, 0.5f); letter(2); gl.Disable(GL_ALPHA_TEST);
    gl.Rectf(80, 84, 86, 96); letter(3); gl.PushMatrix(); gl.Translatef(4, 0, 0); letter(3); gl.PopMatrix();
    gl.Enable(GL_DEPTH_TEST);
    gl.Color3f(0.6f, 0.6f, 0.6f); gl.Rectf(4, 102, 60, 108);
    gl.Color3f(1, 0.3f, 0.3f); gl.RasterPos3f(6, 101, 0.5f); letter(0); letter(1); gl.RasterPos3f(28, 101, -0.5f); letter(0); letter(1);
    gl.Color3f(0, 0.5f, 0); gl.Rectf(26, 98, 50, 104);
    gl.Disable(GL_DEPTH_TEST);
    // Culling, polygon modes and offsets are primitives'.
    gl.Enable(GL_CULL_FACE); gl.CullFace(GL_FRONT_AND_BACK); gl.PolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    gl.Color3f(1, 1, 1); gl.RasterPos2f(70, 101); letter(0); letter(1); letter(2);
    gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL); gl.Disable(GL_CULL_FACE);
    gl.RasterPos2f(4, 115);
    for (int k = 0; k < 13; k++) letter(k);
}

static void scene_draw_pixels(void) {
    static GLubyte bytes[16 * 16 * 4];
    static GLfloat floats[16 * 16 * 4];
    static GLushort shorts[16 * 16 * 4];
    for (int k = 0; k < 16 * 16 * 4; k++) { bytes[k] = (GLubyte)(k * 13 + (k >> 6) * 29); floats[k] = bytes[k] / 200.0f - 0.1f; shorts[k] = (GLushort)(k * 5779 + (k >> 5) * 311); }
    static const struct { GLenum format, type; const void *from; } kinds[24] = {
        {GL_RGBA, GL_UNSIGNED_BYTE, bytes}, {GL_BGRA, GL_UNSIGNED_BYTE, bytes}, {GL_RGB, GL_UNSIGNED_BYTE, bytes}, {GL_BGR, GL_UNSIGNED_BYTE, bytes}, {GL_LUMINANCE, GL_UNSIGNED_BYTE, bytes},
        {GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, bytes}, {GL_ALPHA, GL_UNSIGNED_BYTE, bytes}, {GL_RED, GL_UNSIGNED_BYTE, bytes}, {GL_GREEN, GL_UNSIGNED_BYTE, bytes}, {GL_BLUE, GL_UNSIGNED_BYTE, bytes},
        {GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, bytes}, {GL_RGBA, GL_UNSIGNED_INT_8_8_8_8, bytes}, {GL_RGB, GL_FLOAT, floats}, {GL_RGBA, GL_FLOAT, floats}, {GL_LUMINANCE, GL_FLOAT, floats},
        {GL_RGBA, GL_UNSIGNED_SHORT, shorts}, {GL_RGB, GL_UNSIGNED_SHORT_5_6_5, shorts}, {GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, shorts}, {GL_BGRA, GL_UNSIGNED_SHORT_1_5_5_5_REV, shorts},
        {GL_LUMINANCE_ALPHA, GL_UNSIGNED_SHORT, shorts}, {GL_RGB, GL_SHORT, shorts}, {GL_RGBA, GL_BYTE, bytes}, {GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, bytes}, {GL_RGB, GL_UNSIGNED_BYTE_3_3_2, bytes}};
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.Color3f(1, 0, 0);
    for (int k = 0; k < 24; k++) { gl.WindowPos2i(2 + 16 * (k % 7), 2 + 16 * (k / 7)); gl.DrawPixels(14, 14, kinds[k].format, kinds[k].type, kinds[k].from); }
    // Zooms, parts of a pixel, mirrored; past the window; rows of a larger image.
    static const float zooms[8][2] = {{2, 2}, {0.5f, 1.5f}, {-1, 1}, {1, -1}, {-1.5f, -1.5f}, {3.3f, 0.7f}, {0.4f, 0.4f}, {1.25f, -2}};
    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 16); gl.PixelStorei(GL_UNPACK_SKIP_PIXELS, 3); gl.PixelStorei(GL_UNPACK_SKIP_ROWS, 2);
    for (int k = 0; k < 8; k++) {
        gl.PixelZoom(zooms[k][0], zooms[k][1]);
        gl.WindowPos2f(4 + 15 * k + (zooms[k][0] < 0 ? 12 : 0), 68 + 18 * (k & 1) + (zooms[k][1] < 0 ? 12 : 0) + 0.25f * k);
        gl.DrawPixels(8, 7, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    }
    gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0); gl.PixelStorei(GL_UNPACK_SKIP_PIXELS, 0); gl.PixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    gl.PixelZoom(1, 1);
    gl.WindowPos2i(-5, 108); gl.DrawPixels(16, 16, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    gl.WindowPos2i(120, 120); gl.DrawPixels(16, 16, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    // Fragments like any other: blended, tested, fogged, textured.
    gl.Enable(GL_BLEND); gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); gl.WindowPos2i(14, 108); gl.DrawPixels(16, 16, GL_RGBA, GL_UNSIGNED_BYTE, bytes); gl.Disable(GL_BLEND);
    gl.Enable(GL_ALPHA_TEST); gl.AlphaFunc(GL_GREATER, 0.5f); gl.WindowPos2i(33, 108); gl.DrawPixels(16, 16, GL_RGBA, GL_UNSIGNED_BYTE, bytes); gl.Disable(GL_ALPHA_TEST);
    static const float haze[4] = {0, 1, 0, 1};
    gl.Enable(GL_FOG); gl.Fogi(GL_FOG_MODE, GL_LINEAR); gl.Fogi(GL_FOG_COORD_SRC, GL_FOG_COORD); gl.Fogfv(GL_FOG_COLOR, haze); gl.FogCoordf(0.6f);
    gl.WindowPos2i(52, 108); gl.DrawPixels(16, 16, GL_RGBA, GL_UNSIGNED_BYTE, bytes); gl.Disable(GL_FOG);
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3); gl.Enable(GL_TEXTURE_2D);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexCoord2f(0.3f, 0.7f); gl.WindowPos2i(71, 108); gl.DrawPixels(16, 16, GL_RGBA, GL_UNSIGNED_BYTE, bytes); gl.Disable(GL_TEXTURE_2D);
}

// A framebuffer of depth and stencil in the scene's own depth buffer's place.
static void with_stencil(void) {
    GLuint buffer;
    gl.GenRenderbuffers(1, &buffer);
    gl.BindRenderbuffer(GL_RENDERBUFFER, buffer);
    gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, SIZE, SIZE);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, buffer);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, buffer);
    EXPECT(gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    gl.ClearStencil(3);
    gl.Clear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

// Every stencil value as a color of its own.
static void show_stencil(void) {
    gl.Disable(GL_DEPTH_TEST);
    gl.Enable(GL_STENCIL_TEST); gl.StencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    gl.Enable(GL_BLEND); gl.BlendFunc(GL_ONE, GL_ONE);
    for (int k = 0; k < 8; k++) { gl.StencilFunc(GL_NOTEQUAL, 0, 1u << k); gl.Color3f(k % 3 == 0 ? 0.3f : 0, k % 3 == 1 ? 0.3f : 0, k % 3 == 2 ? 0.4f : 0); gl.Rectf(-1, -1, 1, 1); }
    gl.Disable(GL_BLEND); gl.Disable(GL_STENCIL_TEST);
}

static void scene_depth_pixels(void) {
    with_stencil();
    static GLfloat depths[32 * 32];
    static GLushort shorts[32 * 32];
    static GLuint words[32 * 32];
    for (int k = 0; k < 32 * 32; k++) { depths[k] = (k % 32 + k / 32) / 62.0f; shorts[k] = (GLushort)(depths[k] * 65535); words[k] = ((GLuint)(depths[k] * 16777215) << 8) | (GLuint)(k & 0x5f); }
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    // The color is the raster position's; nothing is written to the depth buffer without the test.
    gl.Color3f(0.3f, 0.3f, 1); gl.WindowPos2i(2, 2); gl.DrawPixels(32, 32, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    gl.Enable(GL_DEPTH_TEST);
    gl.WindowPos2i(36, 2); gl.DrawPixels(32, 32, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    gl.ColorMask(0, 0, 0, 0); gl.DepthFunc(GL_ALWAYS); gl.WindowPos2f(70.2f, 2); gl.PixelZoom(1.5f, 1); gl.DrawPixels(32, 32, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, shorts); gl.PixelZoom(1, 1);
    gl.PixelTransferf(GL_DEPTH_SCALE, 0.5f); gl.PixelTransferf(GL_DEPTH_BIAS, 0.4f); gl.WindowPos2i(2, 36); gl.DrawPixels(32, 32, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    gl.PixelTransferf(GL_DEPTH_SCALE, 1); gl.PixelTransferf(GL_DEPTH_BIAS, 0);
    gl.ColorMask(1, 1, 1, 1); gl.DepthFunc(GL_LESS); gl.Disable(GL_DEPTH_TEST);
    // Depths and stencil values at once, whatever the depth test.
    gl.WindowPos2i(36, 36); gl.DrawPixels(32, 32, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, words);
    // Copied, both, one, then the other.
    gl.WindowPos2i(70, 36); gl.CopyPixels(36, 36, 32, 32, GL_DEPTH_STENCIL);
    gl.Enable(GL_DEPTH_TEST); gl.DepthFunc(GL_ALWAYS);
    gl.Color3f(0.2f, 0.5f, 0.2f); gl.WindowPos2i(2, 70); gl.CopyPixels(70, 2, 40, 32, GL_DEPTH);
    gl.WindowPos2i(44, 70); gl.CopyPixels(36, 36, 32, 32, GL_STENCIL);
    gl.DepthFunc(GL_LESS);
    // What the depths are, as what is nearer than planes.
    gl.Enable(GL_BLEND); gl.BlendFunc(GL_ONE, GL_ONE); gl.DepthMask(0); gl.Color3f(0.11f, 0.07f, 0);
    for (int k = 0; k < 8; k++) { gl.Begin(GL_QUADS); const float z = -0.8937f + 0.2471f * k; gl.Vertex3f(-1, -1, z); gl.Vertex3f(1, -1, z); gl.Vertex3f(1, 1, z); gl.Vertex3f(-1, 1, z); gl.End(); }
    gl.DepthMask(1); gl.Disable(GL_BLEND);
    show_stencil();
}

static void scene_stencil_pixels(void) {
    with_stencil();
    static GLubyte bytes[32 * 32];
    static GLushort shorts[32 * 32];
    static GLfloat floats[32 * 32];
    for (int k = 0; k < 32 * 32; k++) { bytes[k] = (GLubyte)(k * 7 + k / 32 * 3); shorts[k] = (GLushort)(k / 4 + 1024); floats[k] = (float)(k % 32 * 8) + 0.6f; }
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.Enable(GL_STENCIL_TEST); gl.StencilFunc(GL_NEVER, 1, 0xff);      // (Neither the test nor its operations are pixels'.)
    gl.WindowPos2i(2, 2); gl.DrawPixels(32, 32, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, bytes);
    // (Apple's pixels do not heed the stencil mask: compat_state.c checks ours.)
    gl.WindowPos2i(36, 2); gl.DrawPixels(32, 32, GL_STENCIL_INDEX, GL_BYTE, bytes);
    gl.WindowPos2i(70, 2); gl.DrawPixels(32, 32, GL_STENCIL_INDEX, GL_UNSIGNED_SHORT, shorts);
    gl.PixelZoom(0.7f, -1); gl.WindowPos2i(2, 66); gl.DrawPixels(32, 32, GL_STENCIL_INDEX, GL_FLOAT, floats); gl.PixelZoom(1, 1);
    gl.WindowPos2i(36, 36); gl.DrawPixels(32, 32, GL_STENCIL_INDEX, GL_BITMAP, bytes);
    // Shifted, offset, mapped.
    gl.PixelTransferi(GL_INDEX_SHIFT, 1); gl.PixelTransferi(GL_INDEX_OFFSET, 5); gl.WindowPos2i(70, 36); gl.DrawPixels(32, 32, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, bytes);
    gl.PixelTransferi(GL_INDEX_SHIFT, -2);
    static const GLuint table[4] = {0x11, 0x22, 0x44, 0x88};
    gl.PixelMapuiv(GL_PIXEL_MAP_S_TO_S, 4, table); gl.PixelTransferi(GL_MAP_STENCIL, 1);
    gl.WindowPos2i(2, 70); gl.DrawPixels(32, 32, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, bytes);
    gl.PixelTransferi(GL_MAP_STENCIL, 0); gl.PixelTransferi(GL_INDEX_SHIFT, 0); gl.PixelTransferi(GL_INDEX_OFFSET, 0);
    gl.Enable(GL_SCISSOR_TEST); gl.Scissor(40, 74, 20, 50); gl.WindowPos2i(36, 70); gl.DrawPixels(32, 32, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, bytes); gl.Disable(GL_SCISSOR_TEST);
    gl.WindowPos2i(70, 70); gl.CopyPixels(2, 2, 32, 32, GL_STENCIL);
    show_stencil();
}

static void scene_copy_pixels(void) {
    for (int k = 0; k < 6; k++) { vertex_colors(k); gl.Rectf(-1 + 0.1f * k, -1 + 0.08f * k, -0.4f, -0.5f); }
    gl.Color3f(1, 1, 1);
    gl.WindowPos2i(45, 3); gl.CopyPixels(0, 0, 40, 34, GL_COLOR);
    gl.PixelZoom(-1, 1); gl.WindowPos2i(127, 3); gl.CopyPixels(0, 0, 40, 34, GL_COLOR);
    // (No pixel's side at a fragment's center: Apple's rounding of those is uneven.)
    gl.PixelZoom(1.5f, 0.5f); gl.WindowPos2f(2.3f, 45.4f); gl.CopyPixels(0, 0, 40, 34, GL_COLOR);
    // Of what is drawn, itself; partly outside.
    gl.PixelZoom(1, 1); gl.WindowPos2i(10, 52); gl.CopyPixels(2, 45, 40, 34, GL_COLOR);
    gl.PixelTransferf(GL_RED_SCALE, 0.5f); gl.PixelTransferf(GL_GREEN_BIAS, 0.3f); gl.PixelTransferf(GL_BLUE_SCALE, -1); gl.PixelTransferf(GL_BLUE_BIAS, 1);
    gl.WindowPos2i(70, 45); gl.CopyPixels(0, 0, 40, 34, GL_COLOR);
    gl.PixelTransferf(GL_RED_SCALE, 1); gl.PixelTransferf(GL_GREEN_BIAS, 0); gl.PixelTransferf(GL_BLUE_SCALE, 1); gl.PixelTransferf(GL_BLUE_BIAS, 0);
    static const GLfloat turned[3] = {1, 0.5f, 0};
    for (int k = 0; k < 3; k++) gl.PixelMapfv(GL_PIXEL_MAP_R_TO_R + k, 3, turned);
    gl.PixelTransferi(GL_MAP_COLOR, 1); gl.WindowPos2i(2, 90); gl.CopyPixels(0, 0, 40, 34, GL_COLOR); gl.PixelTransferi(GL_MAP_COLOR, 0);
    gl.Enable(GL_BLEND); gl.BlendFunc(GL_ONE, GL_ONE); gl.WindowPos2i(50, 85); gl.CopyPixels(0, 0, 40, 34, GL_COLOR); gl.Disable(GL_BLEND);
    gl.Color3f(1, 0, 0); gl.Rectf(0.8f, 0.7f, 1, 1);
}

static void scene_pixel_transfer(void) {
    static GLubyte bytes[16 * 16 * 4];
    for (int k = 0; k < 16 * 16 * 4; k++) bytes[k] = (GLubyte)(k * 13 + (k >> 6) * 29);
    static GLfloat curve[256], steps[5] = {0, 0.9f, 0.2f, 0.6f, 1};
    static GLushort halves[4] = {0, 65535, 30000, 12345};
    for (int k = 0; k < 256; k++) curve[k] = (float)(k * k) / 65025.0f;
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.PixelTransferf(GL_RED_SCALE, 2); gl.PixelTransferf(GL_GREEN_SCALE, 0.5f); gl.PixelTransferf(GL_BLUE_BIAS, -0.25f); gl.PixelTransferf(GL_ALPHA_BIAS, 0.5f);
    gl.WindowPos2i(2, 2); gl.DrawPixels(16, 16, GL_RGBA, GL_UNSIGNED_BYTE, bytes); gl.WindowPos2i(20, 2); gl.DrawPixels(16, 16, GL_LUMINANCE, GL_UNSIGNED_BYTE, bytes);
    // Textures' pixels too, as they are given, whole and in part.
    GLuint name; gl.GenTextures(1, &name); gl.BindTexture(GL_TEXTURE_2D, name);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    gl.PixelTransferf(GL_RED_SCALE, 1); gl.PixelTransferf(GL_GREEN_SCALE, 1); gl.PixelTransferf(GL_BLUE_BIAS, 0); gl.PixelTransferf(GL_ALPHA_BIAS, 0);
    gl.PixelMapfv(GL_PIXEL_MAP_R_TO_R, 256, curve); gl.PixelMapfv(GL_PIXEL_MAP_G_TO_G, 5, steps); gl.PixelMapusv(GL_PIXEL_MAP_B_TO_B, 4, halves);
    gl.PixelTransferi(GL_MAP_COLOR, 1);
    gl.TexSubImage2D(GL_TEXTURE_2D, 0, 4, 4, 8, 8, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    gl.WindowPos2i(38, 2); gl.DrawPixels(16, 16, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
    gl.PixelTransferi(GL_MAP_COLOR, 0);
    gl.Enable(GL_TEXTURE_2D); gl.Color3f(1, 1, 1);
    gl.Begin(GL_QUADS); gl.TexCoord2f(0, 0); gl.Vertex2f(0, -1); gl.TexCoord2f(1, 0); gl.Vertex2f(0.5f, -1); gl.TexCoord2f(1, 1); gl.Vertex2f(0.5f, -0.5f); gl.TexCoord2f(0, 1); gl.Vertex2f(0, -0.5f); gl.End();
    gl.Disable(GL_TEXTURE_2D);
    // Color indices: by the tables, shifted and offset; bits.
    static const GLfloat red[4] = {0, 1, 0, 1}, green[4] = {0, 0, 1, 0.5f}, blue[2] = {0.2f, 0.8f}, one[1] = {1};
    gl.PixelMapfv(GL_PIXEL_MAP_I_TO_R, 4, red); gl.PixelMapfv(GL_PIXEL_MAP_I_TO_G, 4, green); gl.PixelMapfv(GL_PIXEL_MAP_I_TO_B, 2, blue); gl.PixelMapfv(GL_PIXEL_MAP_I_TO_A, 1, one);
    gl.WindowPos2i(2, 40); gl.DrawPixels(16, 16, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, bytes);
    gl.WindowPos2i(20, 40); gl.DrawPixels(16, 16, GL_COLOR_INDEX, GL_BITMAP, bytes);
    gl.PixelTransferi(GL_INDEX_SHIFT, -3); gl.PixelTransferi(GL_INDEX_OFFSET, 1); gl.WindowPos2i(38, 40); gl.DrawPixels(16, 16, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, bytes);
    gl.PixelTransferi(GL_INDEX_SHIFT, 0); gl.PixelTransferi(GL_INDEX_OFFSET, 0);
}

static void scene_pixel_programs(void) {
    static GLubyte bytes[16 * 16 * 4];
    static GLfloat depths[16 * 16];
    for (int k = 0; k < 16 * 16 * 4; k++) bytes[k] = (GLubyte)(k * 13 + (k >> 6) * 29);
    for (int k = 0; k < 16 * 16; k++) depths[k] = k / 255.0f;
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    // Fragment shaders take pixels: beside a vertex shader, and alone.
    const GLuint programs[4] = {program(NULL, "uniform vec4 tint; void main() { gl_FragColor = gl_Color.bgra * tint; }\n"),
        program("void main() { gl_Position = ftransform(); }\n", "void main() { gl_FragColor = vec4(gl_Color.rg, gl_FragCoord.x / 128.0, 1.0); }\n"),
        program(NULL, "uniform sampler2D s; void main() { gl_FragColor = gl_Color * 0.5 + texture2D(s, gl_TexCoord[0].st) * 0.5; }\n"),
        program(NULL, "void main() { gl_FragColor = vec4(gl_FragCoord.z, gl_Color.g, gl_FogFragCoord, 1.0); }\n")};
    texture(GL_TEXTURE_2D, GL_RGB8, GL_RGB, 3);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (int k = 0; k < 4; k++) {
        gl.UseProgram(programs[k]);
        if (k == 0) gl.Uniform4f(gl.GetUniformLocation(programs[0], "tint"), 1, 0.5f, 1, 1);
        gl.Color3f(1, 0.6f, 0.2f); gl.TexCoord2f(0.3f, 0.7f); gl.FogCoordf(0.4f); gl.Fogi(GL_FOG_COORD_SRC, GL_FOG_COORD);
        gl.WindowPos3f(2, 2 + 30 * k, 0.6f); letter(k); letter(k + 1);
        gl.WindowPos3f(24, 2 + 30 * k, 0.6f); gl.DrawPixels(16, 16, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
        gl.PixelZoom(1.5f, 1.25f); gl.WindowPos3f(44, 2 + 30 * k, 0.6f); gl.DrawPixels(16, 16, GL_RGB, GL_UNSIGNED_BYTE, bytes); gl.PixelZoom(1, 1);
        gl.WindowPos3f(72, 2 + 30 * k, 0.6f); gl.CopyPixels(24, 2, 16, 16, GL_COLOR);
        gl.WindowPos3f(92, 2 + 30 * k, 0.6f); gl.DrawPixels(16, 16, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
        if (k == 0) gl.Uniform4f(gl.GetUniformLocation(programs[0], "tint"), 0, 1, 1, 1);
        gl.WindowPos3f(112, 2 + 30 * k, 0.6f); letter(k);
        gl.Enable(GL_ALPHA_TEST); gl.AlphaFunc(GL_GREATER, 0.4f); gl.WindowPos2i(112, 16 + 30 * k); gl.DrawPixels(14, 14, GL_RGBA, GL_UNSIGNED_BYTE, bytes); gl.Disable(GL_ALPHA_TEST);
    }
    gl.UseProgram(0);
    for (int k = 0; k < 4; k++) gl.DeleteProgram(programs[k]);
}

// Lines and polygons

// Lines every way from the middle, `n` of them, their colors changing along them.
static void star(int n, float r) {
    gl.Begin(GL_LINES);
    for (int k = 0; k < n; k++) {
        const float a = 6.2831853f * (k + 0.3f) / n;
        vertex_colors(k); gl.Vertex2f(0.13f * cosf(a), 0.13f * sinf(a));
        vertex_colors(k + 1); gl.Vertex2f(r * cosf(a), r * sinf(a));
    }
    gl.End();
}

static void zigzag(GLenum mode) {
    static const float at[6][2] = {{-0.83f, -0.71f}, {-0.42f, 0.63f}, {-0.05f, -0.37f}, {0.31f, 0.77f}, {0.52f, 0.11f}, {0.87f, -0.59f}};
    gl.Begin(mode);
    for (int k = 0; k < 6; k++) { vertex_colors(k); gl.Vertex2f(at[k][0], at[k][1]); }
    gl.End();
}

// A cell placed by a matrix: Apple's OpenGL stretches the line stipple where the viewport is smaller than the window. A unit is a pixel,
// for vertices a whole number of them apart: Apple's adds up a strip's lengths where GL counts its fragments, which then agree.
static void placed(int n, int k) {
    gl.LoadIdentity();
    const int s = SIZE / n;
    gl.Translatef(2 * (k % n * s + s / 2 + 0.3f) / SIZE - 1, 2 * (k / n * s + s / 2 + 0.3f) / SIZE - 1, 0);
    gl.Scalef(2.0f / SIZE, 2.0f / SIZE, 1);
}

static void whole_lines(GLenum mode) {
    static const float at[8][2] = {{-17, -15}, {-9, 13}, {-1, -8}, {6, 16}, {11, 2}, {18, -12}, {3, -17}, {-12, -18}};
    gl.Begin(mode);
    for (int k = 0; k < 8; k++) { vertex_colors(k); gl.Vertex2f(at[k][0], at[k][1]); }
    gl.End();
}

static void whole_quad(void) {
    static const float at[4][2] = {{-17, -16}, {18, -14}, {15, 17}, {-15, 13}};
    gl.PolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    gl.Begin(GL_QUADS);
    for (int k = 0; k < 4; k++) { vertex_colors(k); gl.Vertex2f(at[k][0], at[k][1]); }
    gl.End();
    gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL);
}

static void scene_wide_lines(void) {
    static const float widths[4] = {2, 3, 5.4f, 10};
    for (int k = 0; k < 4; k++) { cell(3, k); gl.LineWidth(widths[k]); star(11, 0.93f); }
    for (int k = 4; k < 9; k++) {
        cell(3, k);
        gl.LineWidth(k == 8 ? 1 : 4);
        if (k == 6) gl.ShadeModel(GL_FLAT);
        if (k == 7) { gl.PolygonMode(GL_FRONT_AND_BACK, GL_LINE); colored_quad(0); gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL); } else { zigzag(k & 1 ? GL_LINE_STRIP : GL_LINE_LOOP); }
        gl.ShadeModel(GL_SMOOTH);
    }
}

static void scene_line_stipple(void) {
    static const struct { int factor; GLushort pattern; float width; GLenum mode; } kinds[9] = {
        {1, 0x00ff, 1, GL_LINES}, {1, 0x5555, 1, GL_LINES}, {3, 0x1c47, 1, GL_LINES}, {1, 0x00ff, 1, GL_LINE_STRIP}, {2, 0x0f1f, 1, GL_LINE_LOOP},
        {1, 0x0fff, 4, GL_LINE_STRIP}, {2, 0x3333, 3, GL_LINES}, {1, 0x7070, 1, GL_QUADS}, {4, 0xaaaa, 2, GL_LINE_STRIP}};
    gl.Enable(GL_LINE_STIPPLE);
    for (int k = 0; k < 9; k++) {
        placed(3, k);
        gl.LineStipple(kinds[k].factor, kinds[k].pattern);
        gl.LineWidth(kinds[k].width);
        if (kinds[k].mode == GL_QUADS) whole_quad(); else whole_lines(kinds[k].mode);
    }
}

static void scene_smooth_lines(void) {
    gl.Enable(GL_LINE_SMOOTH);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    static const float widths[4] = {1, 2, 3.5f, 0.5f};
    for (int k = 0; k < 9; k++) {
        cell(3, k);
        gl.LineWidth(widths[k & 3]);
        if (k == 8) { gl.Viewport(0, 0, SIZE, SIZE); placed(3, k); gl.Enable(GL_LINE_STIPPLE); gl.LineStipple(2, 0x0f3f); gl.LineWidth(2); }
        if (k < 4) star(11, 0.93f); else if (k == 8) whole_lines(GL_LINE_STRIP); else if (k == 7) { gl.PolygonMode(GL_FRONT_AND_BACK, GL_LINE); colored_quad(0); gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL); } else zigzag(k & 1 ? GL_LINES : GL_LINE_STRIP);
    }
}

static void scene_polygon_stipple(void) {
    static GLubyte pattern[128], other[128];
    for (int k = 0; k < 128; k++) { pattern[k] = (GLubyte)(k * 37 + (k >> 2) * 5); other[k] = (k >> 4) & 1 ? 0xf0 : 0x3c; }
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.Enable(GL_POLYGON_STIPPLE);
    gl.PolygonStipple(pattern);
    cell(2, 0); colored_quad(0);
    gl.PolygonStipple(other);
    cell(2, 1); colored_quad(0); zigzag(GL_LINES);
    gl.PolygonMode(GL_FRONT_AND_BACK, GL_LINE); cell(2, 2); colored_quad(0); gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    GLuint p = program(NULL, "void main() { gl_FragColor = gl_Color.bgra; }\n");
    gl.UseProgram(p);
    gl.PixelStorei(GL_UNPACK_LSB_FIRST, 1); gl.PolygonStipple(pattern); gl.PixelStorei(GL_UNPACK_LSB_FIRST, 0);
    cell(2, 3); colored_quad(0);
    gl.UseProgram(0);
    gl.DeleteProgram(p);
}

static void flagged(GLenum mode, int n, unsigned hidden) {
    gl.Begin(mode);
    for (int k = 0; k < n; k++) {
        const int pair = mode == GL_TRIANGLES ? k % 3 : k;
        const float a = 6.2831853f * (pair + (mode == GL_TRIANGLES ? 0.4f : 0.2f)) / (mode == GL_TRIANGLES ? 3 : mode == GL_QUADS ? 4 : n);
        const float dx = mode == GL_TRIANGLES ? 0.4f * (k / 3) - 0.2f : 0;
        gl.EdgeFlag(!((hidden >> k) & 1));
        vertex_colors(k);
        gl.Vertex2f(0.7f * cosf(a) + dx, 0.8f * sinf(a));
    }
    gl.End();
    gl.EdgeFlag(1);
}

static void scene_edge_flags(void) {
    static const float corners[8][2] = {{-0.8f, -0.8f}, {0.1f, -0.7f}, {0, 0.1f}, {-0.7f, 0.2f}, {0.2f, -0.2f}, {0.8f, -0.1f}, {0.7f, 0.7f}, {0.1f, 0.8f}};
    static const GLboolean flags[8] = {1, 0, 1, 1, 0, 1, 0, 1};
    static const GLushort order[6] = {0, 1, 2, 4, 5, 6};
    for (int k = 0; k < 9; k++) {
        cell(3, k);
        gl.PolygonMode(GL_FRONT_AND_BACK, k >= 6 ? GL_POINT : GL_LINE);
        gl.PointSize(4);
        switch (k) {
            case 0: flagged(GL_TRIANGLES, 6, 0x0a); break;
            case 1: flagged(GL_QUADS, 4, 0x4); break;
            case 2: flagged(GL_POLYGON, 7, 0x52); break;
            case 3: flagged(GL_TRIANGLE_FAN, 6, 0x3f); break;
            case 4: case 5: case 8:
                gl.EnableClientState(GL_VERTEX_ARRAY); gl.EnableClientState(GL_EDGE_FLAG_ARRAY);
                gl.VertexPointer(2, GL_FLOAT, 0, corners); gl.EdgeFlagPointer(0, flags); gl.Color3f(1, 0.7f, 0.2f);
                if (k == 5) gl.DrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, order); else gl.DrawArrays(GL_QUADS, 0, 8);
                gl.DisableClientState(GL_VERTEX_ARRAY); gl.DisableClientState(GL_EDGE_FLAG_ARRAY);
                break;
            case 6: flagged(GL_TRIANGLES, 6, 0x0a); break;
            default: flagged(GL_POLYGON, 7, 0x12);
        }
    }
}

static void scene_polygon_modes(void) {
    // A mode for each face: turned either way, culled, offset.
    static const GLenum modes[5][2] = {{GL_LINE, GL_FILL}, {GL_FILL, GL_LINE}, {GL_POINT, GL_LINE}, {GL_LINE, GL_POINT}, {GL_POINT, GL_POINT}};
    gl.PointSize(5);
    for (int k = 0; k < 9; k++) {
        cell(3, k);
        gl.PolygonMode(GL_FRONT, modes[k % 5][0]); gl.PolygonMode(GL_BACK, modes[k % 5][1]);
        gl.LineWidth(k > 4 ? 3 : 1);
        if (k == 7) { gl.Enable(GL_CULL_FACE); gl.CullFace(GL_FRONT); }
        gl.PushMatrix(); gl.Scalef(0.45f, 0.9f, 1);
        gl.Translatef(-1.1f, 0, 0); colored_quad(0);
        gl.Translatef(2.2f, 0, 0); gl.Scalef(-1, 1, 1);
        if (k == 6) { gl.Begin(GL_TRIANGLE_STRIP); for (int j = 0; j < 7; j++) { vertex_colors(j); gl.Vertex2f(j * 0.3f - 0.9f, j & 1 ? 0.7f : -0.7f); } gl.End(); } else colored_quad(0);
        gl.PopMatrix();
        gl.Disable(GL_CULL_FACE);
    }
    gl.PolygonMode(GL_FRONT_AND_BACK, GL_FILL);
}

static void scene_line_programs(void) {
    // Lines, sides and stipples with shaders of the program's own, both stages or one: varyings, colors and coordinates go through.
    GLuint whole = program(pass_vertex, "uniform vec4 tint;\nvarying vec2 at;\nvoid main() { gl_FragColor = vec4(gl_Color.rg, fract(at.x * 2.0), 1.0) * tint; }\n");
    GLuint fragment = program(NULL, "uniform vec4 tint;\nvoid main() { gl_FragColor = gl_Color.brga * tint; }\n");
    GLuint vertex = program(pass_vertex, NULL);
    const GLuint used[3] = {whole, fragment, vertex};
    for (int k = 0; k < 9; k++) {
        gl.UseProgram(used[k % 3]);
        if (k % 3 < 2) gl.Uniform4f(gl.GetUniformLocation(used[k % 3], "tint"), 1, 0.8f, 0.6f, 1);
        placed(3, k);
        if (k < 3) {
            gl.LineWidth(5);
            whole_lines(GL_LINES);
        } else if (k < 6) {
            gl.LineWidth(3); gl.Enable(GL_LINE_STIPPLE); gl.LineStipple(1, 0x0f3f);
            whole_lines(GL_LINES);
            gl.Disable(GL_LINE_STIPPLE);
        } else {
            static GLubyte bits[128];
            for (int j = 0; j < 128; j++) bits[j] = j / 4 & 2 ? 0xf0 : 0x3c;
            gl.PolygonStipple(bits); gl.Enable(GL_POLYGON_STIPPLE); gl.LineWidth(3);
            gl.Begin(GL_QUADS);
            for (int j = 0; j < 4; j++) { vertex_colors(j); gl.Vertex2f(j == 1 || j == 2 ? 17 : -17, j > 1 ? 17 : -17); }
            gl.End();
            gl.Disable(GL_POLYGON_STIPPLE);
            whole_lines(GL_LINES);
        }
    }
    gl.LineWidth(1);
    gl.UseProgram(0);
    gl.DeleteProgram(whole); gl.DeleteProgram(fragment); gl.DeleteProgram(vertex);
}
// Evaluators: curves and surfaces of each kind of map, as points, lines and filled, among vertices given, and grids.
static void hills(int rational) {
    float p[4][4][4];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) {
        const float w = rational ? 1 + 0.5f * (float)((i + j) % 2) : 1;
        p[i][j][0] = (i - 1.5f) * w; p[i][j][1] = (j - 1.5f) * w; p[i][j][2] = ((i == 1 || i == 2) && (j == 1 || j == 2) ? 2.0f : i == 3 ? -1.0f : 0.0f) * w; p[i][j][3] = w;
    }
    gl.Map2f(rational ? GL_MAP2_VERTEX_4 : GL_MAP2_VERTEX_3, 0, 1, 16, 4, 0, 1, 4, 4, &p[0][0][0]);
    gl.Enable(rational ? GL_MAP2_VERTEX_4 : GL_MAP2_VERTEX_3);
}

static void scene_evaluators(void) {
    static const float curve[4][3] = {{-0.9f, -0.5f, 0}, {-0.4f, 1.2f, 0}, {0.2f, -1.3f, 0}, {0.9f, 0.6f, 0}};
    static const float shades[3][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0.2f, 0.4f, 1, 1}};
    static const double wide[2][6] = {{-0.9, 0.9, 0, 9, 9, 9}, {0.9, 0.2, 0, 9, 9, 9}};
    // A curve with its colors, its points, and one whose points are doubles apart.
    gl.Viewport(0, 64, 64, 64);
    gl.Map1f(GL_MAP1_VERTEX_3, 0, 1, 3, 4, &curve[0][0]); gl.Map1f(GL_MAP1_COLOR_4, 0, 1, 4, 3, &shades[0][0]);
    gl.Enable(GL_MAP1_VERTEX_3); gl.Enable(GL_MAP1_COLOR_4);
    gl.Begin(GL_LINE_STRIP);
    for (int k = 0; k <= 20; k++) gl.EvalCoord1f(k / 20.0f);
    gl.End();
    gl.PointSize(4);
    gl.MapGrid1f(8, 0, 1); gl.EvalMesh1(GL_POINT, 1, 7);
    gl.Disable(GL_MAP1_COLOR_4);
    gl.Color3f(1, 1, 0);
    gl.Map1d(GL_MAP1_VERTEX_3, -1, 3, 6, 2, &wide[0][0]); gl.MapGrid1d(4, -1, 3); gl.EvalMesh1(GL_LINE, 0, 4);
    // Vertices given among those evaluated: the current values are theirs.
    gl.Viewport(64, 64, 64, 64);
    gl.Enable(GL_MAP1_COLOR_4);
    gl.Map1f(GL_MAP1_VERTEX_3, 0, 1, 3, 4, &curve[0][0]);
    gl.Begin(GL_TRIANGLES);
    gl.Color3f(1, 0, 1); gl.EvalPoint1(0); gl.Vertex2f(0.9f, -0.9f); gl.EvalCoord1f(0.5f);
    gl.Vertex2f(-0.9f, 0.9f); gl.EvalCoord1f(1); gl.Vertex2f(0.1f, 0.9f);
    gl.End();
    gl.Rectf(-0.9f, -0.9f, -0.5f, -0.6f);
    gl.Disable(GL_MAP1_VERTEX_3); gl.Disable(GL_MAP1_COLOR_4);
    // Surfaces, lit by the normals made for them, or their own, with coordinates.
    lights();
    gl.Enable(GL_DEPTH_TEST);
    gl.Color3f(1, 1, 1);
    for (int k = 0; k < 2; k++) {
        gl.Viewport(k * 64, 0, 64, 64);
        perspective();
        gl.Rotatef(-50, 1, 0, 0); gl.Rotatef(28, 0, 0, 1);
        hills(k);
        // (Apple makes a rational surface's normals without the slope of w: compat_state.c has GL's.)
        if (k == 0) gl.Enable(GL_AUTO_NORMAL);
        gl.MapGrid2f(12, 0, 1, 10, 0, 1);
        if (k == 1) {
            static const float st[2][2][2] = {{{0, 0}, {0, 2}}, {{2, 0}, {2, 2}}}, n[1][1][3] = {{{0, 0, 1}}};
            GLuint t = texture(GL_TEXTURE_2D, GL_RGBA, GL_RGBA, 4);
            gl.Enable(GL_TEXTURE_2D);
            gl.Map2f(GL_MAP2_TEXTURE_COORD_2, 0, 1, 4, 2, 0, 1, 2, 2, &st[0][0][0]); gl.Enable(GL_MAP2_TEXTURE_COORD_2);
            gl.Map2f(GL_MAP2_NORMAL, 0, 1, 3, 1, 0, 1, 3, 1, &n[0][0][0]); gl.Enable(GL_MAP2_NORMAL);
            gl.EvalMesh2(GL_FILL, 0, 12, 0, 10);
            gl.Disable(GL_TEXTURE_2D); gl.Disable(GL_LIGHTING); gl.Disable(GL_MAP2_TEXTURE_COORD_2); gl.Disable(GL_MAP2_NORMAL); gl.DeleteTextures(1, &t);
        } else {
            static const float level[3] = {0, 0, 1};
            gl.Map2f(GL_MAP2_NORMAL, 0, 1, 3, 1, 0, 1, 3, 1, level); gl.Enable(GL_MAP2_NORMAL);
            gl.EvalMesh2(GL_FILL, 0, 6, 0, 10);
            gl.Disable(GL_MAP2_NORMAL);
            gl.EvalMesh2(GL_FILL, 6, 12, 0, 10);
            gl.Disable(GL_LIGHTING);
            gl.Translatef(0, 0, 0.02f);
            gl.Color3f(1, 1, 0); gl.EvalMesh2(GL_POINT, 0, 12, 2, 4);
            gl.Enable(GL_LIGHTING);
        }
        gl.Disable(GL_AUTO_NORMAL);
        gl.Disable(k ? GL_MAP2_VERTEX_4 : GL_MAP2_VERTEX_3);
    }
    gl.Disable(GL_DEPTH_TEST);
}

// What feedback and selection give the application: value for value as Apple's. `fed_case` draws, `k` of them.
static GLuint fed_list;
// Makes each polygon of `n` values begin at its least corner: GL does not say which is first.
static void turn_polygons(float *v, int n, int each) {
    static const int sizes[8] = {1, 1, 2, 0, 1, 1, 1, 2};
    for (int at = 0; at < n;) {
        const int token = (int)v[at++] - GL_PASS_THROUGH_TOKEN;
        if (token < 0 || token > 7) return;
        if (token == 0) { at++; continue; }
        if (token != GL_POLYGON_TOKEN - GL_PASS_THROUGH_TOKEN) { at += sizes[token] * each; continue; }
        const int count = (int)v[at++];
        float turned[16 * 12];
        int least = 0;
        EXPECT(count <= 16);
        // (By a mix of x and y that no two corners here share.)
        for (int k = 1; k < count; k++) if (v[at + k * each] + 1.7f * v[at + k * each + 1] < v[at + least * each] + 1.7f * v[at + least * each + 1] - 0.01f) least = k;
        for (int k = 0; k < count; k++) memcpy(turned + k * each, v + at + (k + least) % count * each, sizeof(float) * (size_t)each);
        memcpy(v + at, turned, sizeof(float) * (size_t)(count * each));
        at += count * each;
    }
}

static void fed_modes(float size, unsigned hidden) {
    static const GLenum modes[10] = {GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_LINE_LOOP, GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN, GL_QUADS, GL_QUAD_STRIP, GL_POLYGON};
    for (int m = 0; m < 10; m++) {
        gl.PassThrough((float)m);
        gl.LoadName((GLuint)m);
        gl.Begin(modes[m]);
        for (int k = 0; k < 8; k++) {
            const float a = k * 0.785398f + 0.1f;
            vertex_colors(k + m);
            gl.TexCoord2f(k * 0.25f, m * 0.5f);
            // (Apple's feedback leaves out sides of strips and fans by their flags too, which GL gives polygons, triangles and quadrilaterals alone.)
            gl.EdgeFlag(!(hidden >> k & 1) || (m != 4 && m != 7 && m != 9));
            if (modes[m] == GL_TRIANGLE_STRIP || modes[m] == GL_QUAD_STRIP) gl.Vertex3f(size * (-0.6f + 0.4f * (k / 2)), size * (k & 1 ? 0.7f : -0.7f), 0.1f * k - 0.3f);
            else gl.Vertex3f(size * cosf(a), size * sinf(a), 0.3f);
        }
        gl.End();
        gl.EdgeFlag(GL_TRUE);
    }
}

#define FED_CASES 14
static const char *const fed_names[FED_CASES] = {"inside", "clipped", "flat", "lines and points", "culled", "lit", "two sides", "planes", "arrays", "elements", "pixels", "list", "evaluated", "perspective"};
static void fed_case(int k) {
    static const float at[6][3] = {{-0.5f, -0.5f, 0}, {0.5f, -0.5f, 0.2f}, {0.6f, 0.5f, 0.4f}, {-0.5f, 0.5f, 0.6f}, {0, 0, -0.5f}, {3, 0.1f, 0}};
    static const float tints[6][4] = {{1, 0, 0, 1}, {0, 1, 0, 0.5f}, {0, 0, 1, 1}, {1, 1, 0, 1}, {1, 0.5f, 0, 1}, {0.2f, 0.4f, 0.6f, 0.8f}};
    static const unsigned short order[8] = {3, 2, 1, 1, 0, 3, 4, 5};
    static const double plane[2][4] = {{1, 0.3, 0, 0.2}, {-0.2, -1, 0.1, 0.4}};
    static unsigned char dots[64];
    switch (k) {
        case 0: fed_modes(0.8f, 0); break;
        case 1: fed_modes(1.4f, 0); break;
        case 2: gl.ShadeModel(GL_FLAT); fed_modes(0.8f, 0); break;
        case 3: gl.PolygonMode(GL_FRONT, GL_LINE); gl.PolygonMode(GL_BACK, GL_POINT); fed_modes(0.8f, 0x25); break;
        case 4: gl.Enable(GL_CULL_FACE); gl.FrontFace(GL_CW); fed_modes(0.8f, 0); break;
        case 5: lights(); gl.Enable(GL_COLOR_MATERIAL); fed_modes(0.8f, 0); break;
        case 6: {
            const float red[4] = {0.8f, 0.2f, 0.1f, 1}, blue[4] = {0.1f, 0.2f, 0.9f, 0.5f};
            lights(); gl.LightModeli(GL_LIGHT_MODEL_TWO_SIDE, 1); gl.Materialfv(GL_FRONT, GL_DIFFUSE, red); gl.Materialfv(GL_BACK, GL_DIFFUSE, blue); fed_modes(0.8f, 0); break;
        }
        case 7: for (int j = 0; j < 2; j++) { gl.ClipPlane(GL_CLIP_PLANE0 + (GLenum)j, plane[j]); gl.Enable(GL_CLIP_PLANE0 + (GLenum)j); } fed_modes(0.8f, 0); break;
        case 8: case 9:
            gl.VertexPointer(3, GL_FLOAT, 0, at); gl.EnableClientState(GL_VERTEX_ARRAY); gl.ColorPointer(4, GL_FLOAT, 0, tints); gl.EnableClientState(GL_COLOR_ARRAY);
            if (k == 8) { gl.DrawArrays(GL_TRIANGLE_STRIP, 0, 5); gl.DrawArrays(GL_LINES, 2, 4); }
            else { gl.DrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, order); gl.DrawElements(GL_LINE_STRIP, 8, GL_UNSIGNED_SHORT, order); }
            gl.DisableClientState(GL_VERTEX_ARRAY); gl.DisableClientState(GL_COLOR_ARRAY);
            break;
        case 10:
            gl.TexCoord2f(0.3f, 0.6f); gl.Color4f(0.2f, 0.4f, 0.6f, 0.8f); gl.RasterPos3f(0.25f, -0.5f, 0.5f);
            gl.Bitmap(8, 8, 1, 1, 9, 2, dots); gl.Bitmap(0, 0, 0, 0, 3, 3, NULL); gl.PixelZoom(2, 2);
            gl.DrawPixels(4, 4, GL_RGBA, GL_UNSIGNED_BYTE, dots); gl.CopyPixels(0, 0, 4, 4, GL_COLOR);
            gl.RasterPos2f(4, 0); gl.Bitmap(8, 8, 1, 1, 9, 2, dots); gl.PixelZoom(1, 1);
            break;
        case 11: gl.CallList(fed_list); break;
        case 12: for (int j = 0; j < 2; j++) {
                gl.LoadIdentity(); hills(j); if (j) gl.Disable(GL_AUTO_NORMAL); else gl.Enable(GL_AUTO_NORMAL); lights(); gl.Scalef(0.5f, 0.5f, 0.2f);
                gl.MapGrid2f(3, 0, 1, 2, 0, 1); gl.EvalMesh2(GL_POINT, 0, 3, 0, 2); gl.EvalMesh2(GL_LINE, 0, 1, 0, 2);
                gl.Disable(j ? GL_MAP2_VERTEX_4 : GL_MAP2_VERTEX_3);
            }
            break;
        default: perspective(); gl.Rotatef(40, 0, 1, 0); gl.Rotatef(30, 1, 0, 0); gl.Translatef(0, 0, 2.2f); cube(); gl.DepthRange(0.25, 0.75); gl.Viewport(10, 20, 60, 40);
            // (No corner of the view within a polygon: colors there depend on which plane clips first.)
            gl.LoadIdentity(); gl.Translatef(0.6f, 0, -2); gl.Rotatef(30, 0, 1, 0); fed_modes(0.8f, 0);
            break;
    }
}

static void scene_render_modes(void) {
    static float values[2][FED_CASES][5][8192];
    static int counts[2][FED_CASES][5];
    static GLuint hits[2][FED_CASES][256];
    static int records[2][FED_CASES];
    int bad = 0;
    fed_list = gl.GenLists(1);
    gl.NewList(fed_list, GL_COMPILE);
    gl.PassThrough(77); gl.PushName(5); gl.Rectf(-0.5f, -0.4f, 0.3f, 0.2f); gl.PopName(); gl.Translatef(0.1f, 0.1f, 0); gl.Color3f(0, 1, 1); gl.Rectf(-0.5f, -0.4f, 0.3f, 0.2f);
    gl.EndList();
    for (int k = 0; k < FED_CASES; k++) {
        for (int type = 0; type < 6; type++) {
            gl.PushAttrib(GL_ALL_ATTRIB_BITS);
            gl.MatrixMode(GL_PROJECTION); gl.LoadIdentity(); gl.MatrixMode(GL_MODELVIEW); gl.LoadIdentity();
            if (type < 5) {
                static const GLenum types[5] = {GL_2D, GL_3D, GL_3D_COLOR, GL_3D_COLOR_TEXTURE, GL_4D_COLOR_TEXTURE};
                gl.FeedbackBuffer(8192, types[type], values[tezhip][k][type]);
                gl.RenderMode(GL_FEEDBACK);
                fed_case(k);
                counts[tezhip][k][type] = gl.RenderMode(GL_RENDER);
                static const int each[5] = {2, 3, 7, 11, 12};
                turn_polygons(values[tezhip][k][type], counts[tezhip][k][type], each[type]);
            } else {
                gl.SelectBuffer(256, hits[tezhip][k]);
                gl.RenderMode(GL_SELECT);
                gl.InitNames(); gl.PushName(99); gl.PushName(100);
                fed_case(k);
                gl.PopName();
                records[tezhip][k] = gl.RenderMode(GL_RENDER);
            }
            gl.PopAttrib();
            const GLenum error = gl.GetError();
            if (error) { bad++; fprintf(stderr, "%s: %s: GL error 0x%x\n", tezhip ? "tezhip" : "apple", fed_names[k], error); }
        }
        if (!tezhip) continue;
        // (Apple gives the vertices their own colors under GL_FLAT, GL the provoking one's: compat_state.c.)
        for (int type = 0; type < (k == 2 ? 2 : 5); type++) {
            int first = -1;
            const float *a = values[0][k][type], *b = values[1][k][type];
            for (int j = 0; first < 0 && j < counts[0][k][type] && j < counts[1][k][type]; j++) if (fabsf(a[j] - b[j]) > 2e-3f) first = j;
            if (first < 0 && counts[0][k][type] == counts[1][k][type]) continue;
            bad++;
            fprintf(stderr, "feedback, %s, type %d: %d values, Apple's %d; from %d:", fed_names[k], type, counts[1][k][type], counts[0][k][type], first);
            for (int j = first < 4 ? 0 : first - 4; j < first + 12; j++) fprintf(stderr, " %g/%g", b[j], a[j]);
            fprintf(stderr, "\n");
        }
        // (Depths of 32 bits, as near as a float's.)
        int same = records[0][k] == records[1][k], at = 0;
        for (int r = 0; same && r < records[0][k]; r++) {
            const GLuint *a = hits[0][k] + at, *b = hits[1][k] + at;
            same = a[0] == b[0] && fabs((double)a[1] - b[1]) < 4096 && fabs((double)a[2] - b[2]) < 4096 && !memcmp(a + 3, b + 3, 4 * a[0]);
            at += 3 + (int)a[0];
        }
        if (!same) {
            bad++;
            fprintf(stderr, "selection, %s: %d records, Apple's %d:", fed_names[k], records[1][k], records[0][k]);
            for (int j = 0; j < 24; j++) fprintf(stderr, " %u/%u", hits[1][k][j], hits[0][k][j]);
            fprintf(stderr, "\n");
        }
    }
    gl.DeleteLists(fed_list, 1);
    // Nothing of it was drawn, and drawing goes on.
    gl.Color3f(bad ? 1 : 0, bad ? 0 : 1, 0);
    gl.Rectf(-0.5f, -0.5f, 0.5f, 0.5f);
}


// Assembly programs (GL_ARB_vertex_program, GL_ARB_fragment_program).
static GLuint assembly(GLenum target, const char *text) {
    GLuint p;
    GLint at = -1;
    gl.GenProgramsARB(1, &p);
    gl.BindProgramARB(target, p);
    gl.ProgramStringARB(target, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(text), text);
    if (!listed) gl.GetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &at);
    if (at != -1) { fprintf(stderr, "%s: %s, at %d of:\n%s", tezhip ? "tezhip" : "apple", gl.GetString(GL_PROGRAM_ERROR_STRING_ARB), at, text); exit(1); }
    return p;
}

static void assembled_quad(float r) {
    gl.Begin(GL_QUADS);
    gl.Color4f(1, 0.1f, 0.3f, 0.9f); gl.MultiTexCoord4f(GL_TEXTURE0, -r, -r, 0.3f, 1.5f); gl.MultiTexCoord4f(GL_TEXTURE1, 0.7f, -r, r, 0.4f); gl.Vertex2f(-0.9f, -0.9f);
    gl.Color4f(0.2f, 1, 0.1f, 0.4f); gl.MultiTexCoord4f(GL_TEXTURE0, r, -r, 0.6f, 1); gl.MultiTexCoord4f(GL_TEXTURE1, -r, 0.5f, 0.2f, 1.1f); gl.Vertex2f(0.9f, -0.9f);
    gl.Color4f(0.3f, 0.2f, 1, 0.1f); gl.MultiTexCoord4f(GL_TEXTURE0, r, r, -0.8f, 0.5f); gl.MultiTexCoord4f(GL_TEXTURE1, 0.1f, r, -r, 0.8f); gl.Vertex2f(0.9f, 0.9f);
    gl.Color4f(0.8f, 0.9f, 0.7f, 1); gl.MultiTexCoord4f(GL_TEXTURE0, -r, r, 0.1f, 2); gl.MultiTexCoord4f(GL_TEXTURE1, r, 0.2f, 0.9f, 0.3f); gl.Vertex2f(-0.9f, 0.9f);
    gl.End();
}

// Every instruction, its result brought within a color's range.
static const char *const both_operations[] = {"ABS r, a;", "ADD r, a, -b;", "DP3 r, a, b;", "DP4 r, a.wzyx, b;", "DPH r, a, b.yzwx;", "DST r, a, b;", "EX2 r, a.x;", "FLR r, a;", "FRC r, a;",
    "LG2 r, b.w;", "LIT r, a.xyzw;", "MAD r, a, b, -a.w;", "MAX r, a, b;", "MIN r, a, b;", "MOV r, -a.zxyw;", "MUL r, a, b;", "POW r, b.w, a.x;", "RCP r, b.w;", "RSQ r, -b.w;",
    "SGE r, a, b;", "SLT r, a, b;", "SUB r, a, b;", "SWZ r, a, -y, 1, 0, x;", "XPD r, a, b; MOV r.w, 1;", "MOV r.xz, a; MOV r.yw, b.x; MUL r.w, r, r.x;", "ADD r, a, 0.5; MAD r, r, {0.5, -1}, state.matrix.mvp.row[1];"};
#define BOTH (int)(sizeof both_operations / sizeof both_operations[0])

static void scene_assembly_vertex(void) {
    static const char *const others[] = {"EXP r, a.x; MUL r.x, r, 0.25;", "LOG r, a.y; MUL r.x, r, 0.25;", "PARAM c[4] = { {1, 0, 0, 1}, {0, 1}, 0.5, state.matrix.projection.row[2] }; ADDRESS d; ARL d.x, b.w; MOV r, c[d.x+1];",
        "ADDRESS d; ARL d.x, -a.x; PARAM m[] = { program.env[4..9], program.local[0..1] }; ADD r, m[d.x + 3], m[0];"};
    char text[1000];
    GLuint p[BOTH + 4];
    for (int k = 0; k < 6; k++) gl.ProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 4 + k, 0.1f * k, 0.7f - 0.1f * k, k & 1, 1);
    gl.Enable(GL_VERTEX_PROGRAM_ARB);
    for (int k = 0; k < BOTH + 4; k++) {
        snprintf(text, sizeof text, "!!ARBvp1.0\n# %d\nATTRIB a = vertex.texcoord[0];\nATTRIB b = vertex.attrib[9];\nTEMP r;\nPARAM half = 0.5;\n%s\n"
            "MAD result.color, r, 0.25, half;\nDP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\nDP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n"
            "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\nDP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\nEND\n", k, k < BOTH ? both_operations[k] : others[k - BOTH]);
        p[k] = assembly(GL_VERTEX_PROGRAM_ARB, text);
        gl.ProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 1, 0.3f, 0.2f, 0.9f, 1);
        cell(6, k);
        assembled_quad(1.7f);
    }
    gl.Disable(GL_VERTEX_PROGRAM_ARB);
    gl.DeleteProgramsARB(BOTH + 4, p);
}

static void scene_assembly_fragment(void) {
    static const char *const others[] = {"CMP r, a, b, a.w;", "COS r, a.x;", "LRP r, b, a, a.w;", "SIN r, a.y;", "SCS r.xy, a.x; MOV r.zw, 0;", "ADD_SAT r, a, b;", "MUL_SAT r.xz, a, 3; MOV r.yw, fragment.color.brga;",
        "KIL a.xxyy; MOV r, b;", "MUL r, fragment.position, {0.01, 0.01, 1, 1};", "MOV r, fragment.color.secondary;"};
    char text[1000];
    GLuint p[BOTH + 10];
    gl.Enable(GL_FRAGMENT_PROGRAM_ARB);
    gl.SecondaryColor3f(0.7f, 0.2f, 0.4f);
    for (int k = 0; k < BOTH + 10; k++) {
        snprintf(text, sizeof text, "!!ARBfp1.0\n# %d\nATTRIB a = fragment.texcoord[0];\nATTRIB b = fragment.texcoord[1];\nTEMP r;\nPARAM half = 0.5;\n%s\nMAD result.color, r, 0.25, half;\nEND\n", k,
            k < BOTH ? both_operations[k] : others[k - BOTH]);
        p[k] = assembly(GL_FRAGMENT_PROGRAM_ARB, text);
        cell(6, k);
        assembled_quad(1.7f);
    }
    gl.Disable(GL_FRAGMENT_PROGRAM_ARB);
    gl.DeleteProgramsARB(BOTH + 10, p);
}

static void scene_assembly_textures(void) {
    static const float fog[4] = {0.9f, 0.7f, 0.2f, 1};
    static const char *const bodies[] = {"TEX result.color, fragment.texcoord[0], texture[0], 2D;", "TXP result.color, fragment.texcoord[0], texture[0], 2D;", "TEX result.color, fragment.texcoord[1], texture[1], 3D;",
        "TEX result.color, fragment.texcoord[1], texture[2], CUBE;", "TEMP t; MUL t, fragment.texcoord[0], 8; TEX result.color, t, texture[3], RECT;", "TXB result.color, fragment.texcoord[0], texture[4], 1D;",
        "TEMP t, u; TEX t, fragment.texcoord[0], texture, 2D; MAD t, t, 0.5, fragment.texcoord[1]; TEX u, t, texture[1], 3D; TEX t, t.yxzw, texture[0], 2D; MUL result.color, t, u;",
        "TEX result.color, fragment.texcoord[0], texture[5], SHADOW2D;", "TXP result.color, fragment.texcoord[0], texture[5], SHADOW2D;",
        "MOV result.color, fragment.color;", "MOV result.color, fragment.color;", "MOV result.color, fragment.color;", "MOV result.color, fragment.color; MOV result.depth.z, fragment.texcoord[0].x;",
        "TEMP t; TEX t, fragment.texcoord[0], texture[0], 2D; MUL t.a, t, fragment.color; MOV result.color, t;"};
    static const char *const options[] = {"", "", "", "", "", "", "", "OPTION ARB_fragment_program_shadow;", "OPTION ARB_fragment_program_shadow;", "OPTION ARB_fog_linear;", "OPTION ARB_fog_exp;",
        "OPTION ARB_fog_exp2; OPTION ARB_precision_hint_nicest;", "", ""};
    GLuint p[14];
    char text[1000];
    unsigned char texels[8 * 8 * 8 * 4];
    for (int k = 0; k < (int)sizeof texels; k++) texels[k] = (unsigned char)(k * 37 + (k >> 5) * 11);
    texture(GL_TEXTURE_2D, GL_RGBA8, GL_RGBA, 4);
    gl.ActiveTexture(GL_TEXTURE1);
    GLuint solid[2];
    gl.GenTextures(2, solid);
    gl.BindTexture(GL_TEXTURE_3D, solid[0]);
    gl.TexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 4, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    gl.ActiveTexture(GL_TEXTURE2);
    gl.BindTexture(GL_TEXTURE_CUBE_MAP, solid[1]);
    gl.TexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (int f = 0; f < 6; f++) gl.TexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels + 64 * f);
    gl.ActiveTexture(GL_TEXTURE3);
    GLuint other;
    gl.GenTextures(1, &other);
    gl.BindTexture(GL_TEXTURE_RECTANGLE_ARB, other);
    gl.TexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexImage2D(GL_TEXTURE_RECTANGLE_ARB, 0, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    gl.ActiveTexture(GL_TEXTURE4);
    gl.GenTextures(1, &other);
    gl.BindTexture(GL_TEXTURE_1D, other);
    gl.TexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexImage1D(GL_TEXTURE_1D, 0, GL_RGBA8, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels + 99);
    gl.ActiveTexture(GL_TEXTURE5);
    float depths[64];
    for (int k = 0; k < 64; k++) depths[k] = (k * 5 % 64) / 64.0f;
    gl.GenTextures(1, &other);
    gl.BindTexture(GL_TEXTURE_2D, other);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_R_TO_TEXTURE);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 8, 8, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.Fogfv(GL_FOG_COLOR, fog);
    gl.Fogf(GL_FOG_START, 0.2f);
    gl.Fogf(GL_FOG_END, 1.6f);
    gl.Fogf(GL_FOG_DENSITY, 0.8f);
    gl.Fogi(GL_FOG_COORDINATE_SOURCE, GL_FOG_COORDINATE);
    gl.Enable(GL_FRAGMENT_PROGRAM_ARB);
    for (int k = 0; k < 14; k++) {
        snprintf(text, sizeof text, "!!ARBfp1.0\n%s\n%s\nEND\n", options[k], bodies[k]);
        p[k] = assembly(GL_FRAGMENT_PROGRAM_ARB, text);
        cell(4, k);
        gl.FogCoordf(0.9f);
        if (k == 12) { gl.Enable(GL_DEPTH_TEST); gl.Rectf(-0.5f, -0.5f, 0.5f, 0.5f); }
        if (k == 13) { gl.Enable(GL_ALPHA_TEST); gl.AlphaFunc(GL_GREATER, 0.4f); }
        assembled_quad(k < 2 ? 1.3f : 0.9f);
        gl.Disable(GL_DEPTH_TEST);
        gl.Disable(GL_ALPHA_TEST);
    }
    gl.Disable(GL_FRAGMENT_PROGRAM_ARB);
    gl.DeleteProgramsARB(14, p);
}

// What the programs read of the state, each a stripe of a cell: `n` vectors.
static const char *const vertex_state[] = {"state.material.ambient", "state.material.diffuse", "state.material.back.specular", "state.material.emission", "state.material.shininess", "state.light[0].diffuse",
    "state.light[3].position", "state.light[3].attenuation", "state.light[6].spot.direction", "state.light[0].half", "state.lightmodel.ambient", "state.lightmodel.scenecolor", "state.lightmodel.back.scenecolor",
    "state.lightprod[0].diffuse", "state.lightprod[3].back.ambient", "state.fog.color", "state.fog.params", "state.matrix.modelview.row[0]", "state.matrix.modelview.inverse.row[3]", "state.matrix.modelview.transpose.row[3]",
    "state.matrix.projection.invtrans.row[2]", "state.matrix.mvp.inverse.row[1]", "state.matrix.texture[1].row[0]", "state.matrix.program[3].row[2]", "program.env[7]", "program.local[2]",
    "state.texgen[1].eye.t", "state.texgen.object.s", "state.clip[1].plane", "state.point.size", "state.point.attenuation"};
static const char *const fragment_state[] = {"state.texenv[1].color", "state.depth.range"};

static void scene_assembly_state(void) {
    static const float plane[4] = {0.3f, -0.2f, 0.5f, 0.7f}, texture_color[4] = {0.2f, 0.9f, 0.6f, 0.4f}, attenuation[3] = {0.8f, 0.1f, 0.05f};
    static const double clip[4] = {0.4, 0.1, -0.3, 0.9};
    GLuint p[2 * 33];
    int made = 0;
    perspective();
    gl.Rotatef(20, 0.3f, 1, 0.1f);
    lights();
    gl.Disable(GL_LIGHTING);
    gl.Lightf(GL_LIGHT3, GL_LINEAR_ATTENUATION, 0.25f);
    gl.Lightf(GL_LIGHT3, GL_QUADRATIC_ATTENUATION, 0.5f);
    gl.Materialfv(GL_FRONT, GL_AMBIENT, blue); gl.Materialfv(GL_FRONT, GL_DIFFUSE, green); gl.Materialfv(GL_BACK, GL_SPECULAR, red); gl.Materialfv(GL_FRONT, GL_EMISSION, texture_color);
    gl.Materialf(GL_FRONT, GL_SHININESS, 1.5f);
    gl.LightModelfv(GL_LIGHT_MODEL_AMBIENT, texture_color);
    gl.Fogfv(GL_FOG_COLOR, plane); gl.Fogf(GL_FOG_DENSITY, 0.7f); gl.Fogf(GL_FOG_START, 0.4f); gl.Fogf(GL_FOG_END, 2);
    gl.ActiveTexture(GL_TEXTURE1);
    gl.TexGenfv(GL_T, GL_EYE_PLANE, plane);
    gl.TexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, texture_color);
    gl.MatrixMode(GL_TEXTURE); gl.Translatef(0.3f, 0, 0); gl.Rotatef(30, 0, 0, 1);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.TexGenfv(GL_S, GL_OBJECT_PLANE, plane);
    gl.ClipPlane(GL_CLIP_PLANE1, clip);
    gl.PointSize(1.7f); gl.PointParameterfv(GL_POINT_DISTANCE_ATTENUATION, attenuation); gl.PointParameterf(GL_POINT_SIZE_MIN, 0.5f); gl.PointParameterf(GL_POINT_SIZE_MAX, 1.25f);
    gl.DepthRange(0.2, 0.7);
    gl.MatrixMode(GL_MATRIX3_ARB); gl.LoadIdentity(); gl.Scalef(0.5f, 0.25f, 0.75f); gl.PushMatrix(); gl.Rotatef(40, 1, 0, 0);
    // (Both kinds of program read their own parameters.)
    for (int k = 0; k < 2; k++) {
        const float x = k ? 0.8f : 0.2f;
        gl.ProgramEnvParameter4fARB(k ? GL_FRAGMENT_PROGRAM_ARB : GL_VERTEX_PROGRAM_ARB, 7, x, 1 - x, 0.4f, 1);
    }
    for (int kind = 0; kind < 2; kind++) {
        const GLenum target = kind ? GL_FRAGMENT_PROGRAM_ARB : GL_VERTEX_PROGRAM_ARB;
        const int n = kind ? 26 : 31;
        gl.Enable(target);
        for (int k = 0; k < n + (kind ? 2 : 0); k++) {
            char text[1000];
            const char *what = k < n ? vertex_state[k] : fragment_state[k - n];
            if (kind) snprintf(text, sizeof text, "!!ARBfp1.0\nPARAM s = %s;\nTEMP t;\nMAD t, s, 0.25, 0.5;\nMOV result.color, t;\nEND\n", what);
            else snprintf(text, sizeof text, "!!ARBvp1.0\nPARAM s = %s;\nMAD result.color, s, 0.25, 0.5;\nMOV result.position, vertex.position;\nEND\n", what);
            p[made++] = assembly(target, text);
            gl.ProgramLocalParameter4fARB(target, 2, 0.9f, 0.1f * kind, 0.5f, 1);
            cell(8, k + 32 * kind);
            if (kind) { gl.MatrixMode(GL_MODELVIEW); gl.PushMatrix(); gl.Scalef(20, 20, 1); }
            gl.Rectf(-0.9f, -0.9f, 0.9f, 0.9f);
            if (kind) { gl.Color4f(0, 0, 0, 1); gl.PopMatrix(); }
        }
        gl.Disable(target);
    }
    gl.DeleteProgramsARB(made, p);
}

static void scene_assembly_pairs(void) {
    static const char *shaded = "!!ARBvp1.0\nOPTION ARB_position_invariant;\nTEMP n, l;\nDP3 n.x, state.matrix.modelview.invtrans.row[0], vertex.normal;\nDP3 n.y, state.matrix.modelview.invtrans.row[1], vertex.normal;\n"
        "DP3 n.z, state.matrix.modelview.invtrans.row[2], vertex.normal;\nDP3 l.x, n, n;\nRSQ l.x, l.x;\nMUL n, n, l.x;\nDP3 l.x, n, state.light[0].half;\nMAX l, l.x, 0;\nMUL result.color.xyz, l, vertex.color;\nMOV result.color.w, 1;\n"
        "MOV result.color.back, {0.2, 0.9, 0.9, 1};\nMOV result.texcoord[0], vertex.texcoord;\nADD result.fogcoord.x, vertex.position.x, 1;\nMOV result.color.secondary, {0.3, 0, 0.1, 0};\nEND\n";
    static const char *skinned = "!!ARBvp1.0\nPARAM m[] = { state.matrix.mvp, program.env[0..8] };\nADDRESS a;\nTEMP p;\nARL a.x, vertex.attrib[6].x;\nDP4 p.x, m[a.x + 4], vertex.position;\nDP4 p.y, m[a.x + 5], vertex.position;\nDP4 p.z, m[a.x + 6], vertex.position;\n"
        "MOV p.w, vertex.position.w;\nDP4 result.position.x, m[0], p;\nDP4 result.position.y, m[1], p;\nDP4 result.position.z, m[2], p;\nDP4 result.position.w, m[3], p;\nMOV result.color, vertex.attrib[3];\nMOV result.pointsize.x, 7;\nEND\n";
    static const char *textured = "!!ARBfp1.0\nTEMP t;\nTEX t, fragment.texcoord[0], texture[0], 2D;\nMUL t.rgb, t, fragment.color;\nADD result.color, t, fragment.color.secondary;\nEND\n";
    static const float bones[36] = {0.5f, 0, 0, -0.45f, 0, 0.5f, 0, 0.4f, 0, 0, 1, 0, 0.3f, -0.3f, 0, 0.45f, 0.3f, 0.3f, 0, 0.4f, 0, 0, 1, 0, 0.7f, 0, 0, 0, 0, 0.3f, 0, -0.5f, 0, 0, 1, 0};
    static const float fog[4] = {0.9f, 0.7f, 0.2f, 1};
    static const double clip[4] = {1, 0.5, 0, 0.3};
    texture(GL_TEXTURE_2D, GL_RGBA8, GL_RGBA, 4);
    GLuint a = assembly(GL_VERTEX_PROGRAM_ARB, shaded), b = assembly(GL_FRAGMENT_PROGRAM_ARB, textured), s = assembly(GL_VERTEX_PROGRAM_ARB, skinned);
    gl.BindProgramARB(GL_VERTEX_PROGRAM_ARB, a);
    gl.Enable(GL_DEPTH_TEST);
    for (int k = 0; k < 9; k++) {
        cell(3, k);
        perspective();
        lights();
        gl.Disable(GL_LIGHTING);
        gl.Rotatef(35, 1, 0.7f, 0.2f);
        // Each alone, both, and with what fixed function does around them.
        if (k != 1 && k != 7) gl.Enable(GL_VERTEX_PROGRAM_ARB);
        if (k == 1 || k == 2 || k == 6 || k == 7) gl.Enable(GL_FRAGMENT_PROGRAM_ARB);
        if (k == 3) gl.Enable(GL_TEXTURE_2D);
        if (k == 4) { gl.Fogfv(GL_FOG_COLOR, fog); gl.Fogi(GL_FOG_MODE, GL_LINEAR); gl.Fogf(GL_FOG_START, 0); gl.Fogf(GL_FOG_END, 3); gl.Enable(GL_FOG); gl.Enable(GL_COLOR_SUM); }
        if (k == 5) { gl.Enable(GL_VERTEX_PROGRAM_TWO_SIDE_ARB); gl.Enable(GL_CULL_FACE); gl.CullFace(GL_FRONT); }
        if (k == 6) { gl.ClipPlane(GL_CLIP_PLANE0, clip); gl.Enable(GL_CLIP_PLANE0); }
        if (k == 7) { gl.Enable(GL_LIGHTING); gl.Enable(GL_COLOR_MATERIAL); }
        if (k == 8) {
            gl.MatrixMode(GL_PROJECTION); gl.LoadIdentity(); gl.MatrixMode(GL_MODELVIEW); gl.LoadIdentity();
            gl.BindProgramARB(GL_VERTEX_PROGRAM_ARB, s);
            for (int j = 0; j < 9; j++) gl.ProgramEnvParameter4fvARB(GL_VERTEX_PROGRAM_ARB, j, bones + 4 * j);
            gl.Enable(GL_VERTEX_PROGRAM_POINT_SIZE_ARB);
            for (int j = 0; j < 3; j++) {
                gl.Begin(j == 2 ? GL_POINTS : GL_QUADS);
                gl.VertexAttrib4f(6, 3 * j, 0, 0, 1);
                for (int v = 0; v < 4; v++) { gl.VertexAttrib4f(3, v & 1, j / 2.0f, v / 3.0f, 1); gl.Vertex2f(v == 1 || v == 2 ? 0.8f : -0.8f, v >= 2 ? 0.8f : -0.8f); }
                gl.End();
            }
            gl.Disable(GL_VERTEX_PROGRAM_POINT_SIZE_ARB);
        } else {
            cube();
            // (Where its position is fixed function's own, that draws over it at equal depths.)
            if (k == 0) {
                gl.Disable(GL_VERTEX_PROGRAM_ARB); gl.DepthFunc(GL_EQUAL); gl.Enable(GL_BLEND); gl.BlendFunc(GL_ONE, GL_ONE); cube(); gl.Disable(GL_BLEND); gl.DepthFunc(GL_LESS);
            }
        }
        gl.Disable(GL_VERTEX_PROGRAM_ARB); gl.Disable(GL_FRAGMENT_PROGRAM_ARB); gl.Disable(GL_TEXTURE_2D); gl.Disable(GL_FOG); gl.Disable(GL_COLOR_SUM); gl.Disable(GL_VERTEX_PROGRAM_TWO_SIDE_ARB);
        gl.Disable(GL_CULL_FACE); gl.CullFace(GL_BACK); gl.Disable(GL_CLIP_PLANE0); gl.Disable(GL_LIGHTING); gl.Disable(GL_COLOR_MATERIAL);
    }
    gl.DeleteProgramsARB(1, &a); gl.DeleteProgramsARB(1, &b); gl.DeleteProgramsARB(1, &s);
}


// The formats extensions gave old programs: S3TC's blocks, given and made from colors, sRGB luminances, floats of the old bases and
// the ABGR order.
static void old_cell(int k) {
    const float x = -1 + (float)(k % 5) * 0.4f, y = -1 + (float)(k / 5) * 0.4f;
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    textured_quad(x + 0.02f, y + 0.02f, x + 0.38f, y + 0.38f, 1, 1);
}
static void scene_old_formats(void) {
    static const GLenum blocks[8] = {0x83F0, 0x83F1, 0x83F2, 0x83F3, 0x8C4C, 0x8C4D, 0x8C4E, 0x8C4F};      // DXT1, DXT1 with alpha, DXT3, DXT5; their sRGB twins
    unsigned char bytes[256];
    unsigned seed = 7;
    GLuint t[25];
    gl.GenTextures(25, t);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.Enable(GL_TEXTURE_2D);
    gl.TexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    for (int k = 0; k < 8; k++) {
        for (int i = 0; i < 256; i++) { seed = seed * 1103515245 + 12345; bytes[i] = (unsigned char)(seed >> 16); }
        gl.BindTexture(GL_TEXTURE_2D, t[k]);
        const int size = k % 4 < 2 ? 32 : 64;                 // 8 by 8 texels
        gl.CompressedTexImage2D(GL_TEXTURE_2D, 0, blocks[k], 8, 8, 0, size, bytes);
        gl.CompressedTexSubImage2D(GL_TEXTURE_2D, 0, 4, 4, 4, 4, blocks[k], size / 4, bytes + 100);
        old_cell(k);
    }
    // Colors compressed here: blocks of two colors, which a compressor should keep (Apple's does not keep every pair).
    unsigned char colors[8][8][4];
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
        static const unsigned char two[4][2][4] = {{{255, 0, 0, 255}, {0, 0, 0, 0}}, {{255, 255, 255, 255}, {0, 0, 0, 255}}, {{0, 255, 0, 255}, {0, 255, 0, 255}}, {{0, 0, 255, 0}, {0, 0, 0, 255}}};
        memcpy(colors[y][x], two[(y / 4) * 2 + x / 4][(x ^ y) & 1], 4);
    }
    for (int k = 0; k < 4; k++) {
        gl.BindTexture(GL_TEXTURE_2D, t[8 + k]);
        gl.TexImage2D(GL_TEXTURE_2D, 0, (GLint)blocks[k], 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, colors);
        old_cell(8 + k);
    }
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { bytes[2 * (y * 8 + x)] = (unsigned char)(y * 32 + x * 4); bytes[2 * (y * 8 + x) + 1] = (unsigned char)(255 - x * 30); }
    gl.BindTexture(GL_TEXTURE_2D, t[12]); gl.TexImage2D(GL_TEXTURE_2D, 0, 0x8C47 /* GL_SLUMINANCE8 */, 8, 8, 0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, bytes); old_cell(12);
    gl.BindTexture(GL_TEXTURE_2D, t[13]); gl.TexImage2D(GL_TEXTURE_2D, 0, 0x8C45 /* GL_SLUMINANCE8_ALPHA8 */, 8, 8, 0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, bytes); old_cell(13);
    float floats[64][4];
    for (int i = 0; i < 64; i++) for (int j = 0; j < 4; j++) floats[i][j] = (float)((i * (j + 3)) % 64) / 63;
    static const GLint old[8] = {0x8816, 0x8817, 0x8818, 0x8819, 0x881C, 0x881D, 0x881E, 0x881F};         // alpha, intensity, luminance, luminance and alpha; 32 and 16 bits
    gl.Color4f(1, 0.5f, 0.25f, 1);
    gl.TexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    for (int k = 0; k < 8; k++) {
        gl.BindTexture(GL_TEXTURE_2D, t[14 + k]);
        gl.TexImage2D(GL_TEXTURE_2D, 0, old[k], 8, 8, 0, GL_RGBA, GL_FLOAT, floats);
        old_cell(14 + k);
    }
    gl.BindTexture(GL_TEXTURE_2D, t[22]); gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 8, 0, 0x8000 /* GL_ABGR_EXT */, GL_UNSIGNED_BYTE, colors); old_cell(22);
    gl.BindTexture(GL_TEXTURE_2D, t[23]); gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 8, 0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, bytes); old_cell(23);
    gl.BindTexture(GL_TEXTURE_2D, t[24]); gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 8, 8, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, bytes); old_cell(24);
    gl.DeleteTextures(25, t);
}

// Lines exactly between pixels, and bitmaps at whole coordinates.
static void scene_ties(void) {
    static const GLubyte box[4] = {0xF0, 0x90, 0x90, 0xF0};
    gl.MatrixMode(GL_PROJECTION);
    gl.LoadIdentity();
    gl.Ortho(0, SIZE, 0, SIZE, -1, 1);
    gl.Begin(GL_LINES);
    for (int k = 0; k < 10; k++) { vertex_colors(k); gl.Vertex2f(4, 4.0f + 6 * k); gl.Vertex2f(60, 4.0f + 6 * k); gl.Vertex2f(68.0f + 6 * k, 4); gl.Vertex2f(68.0f + 6 * k, 60); }
    gl.End();
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.Color3f(1, 1, 1);
    for (int k = 0; k < 90; k++) { gl.RasterPos2i(4 + k, 66 + k * 7 % 53); gl.Bitmap(4, 4, 0, 0, 0, 0, box); }
}

// glLogicOp: each operation of a gradient over a gradient, blending enabled all the same; lines drawn by exclusive or, one set
// twice (gone again); a rectangle of glDrawPixels and one of glCopyPixels combined with what they land on. (Host Vulkan writes
// the source, a recorded deviation: this scene is Metal's.)
static void scene_logic(void) {
    gl.Begin(GL_QUADS);
    gl.Color3f(0.1f, 0.9f, 0.3f); gl.Vertex2f(-1, -1); gl.Color3f(0.8f, 0.2f, 0.6f); gl.Vertex2f(1, -1);
    gl.Color3f(1, 0.7f, 0); gl.Vertex2f(1, 1); gl.Color3f(0, 0.4f, 1); gl.Vertex2f(-1, 1);
    gl.End();
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_ONE, GL_ONE);
    gl.Enable(GL_COLOR_LOGIC_OP);
    for (int k = 0; k < 16; k++) {
        const float x = -0.95f + 0.24f * (float)(k % 8), y = k < 8 ? -0.9f : -0.3f;
        gl.LogicOp(GL_CLEAR + k);
        gl.Begin(GL_QUADS);
        gl.Color3f(1, 0, 0.5f); gl.Vertex2f(x, y); gl.Vertex2f(x + 0.2f, y); gl.Color3f(0.2f, 1, 0.7f); gl.Vertex2f(x + 0.2f, y + 0.5f); gl.Vertex2f(x, y + 0.5f);
        gl.End();
    }
    gl.LogicOp(GL_XOR);
    gl.Color3f(1, 1, 1);
    for (int k = 0; k < 3; k++) {
        const float y = 0.31f + 0.1f * (float)(k == 2 ? 0 : k);
        gl.Begin(GL_LINES); gl.Vertex2f(-0.93f, y); gl.Vertex2f(0.93f, y); gl.End();
    }
    unsigned char pixels[16 * 16][4];
    for (int k = 0; k < 256; k++) { pixels[k][0] = (unsigned char)k; pixels[k][1] = (unsigned char)(255 - k); pixels[k][2] = (unsigned char)(16 * k); pixels[k][3] = 255; }
    gl.RasterPos2f(-0.8f, 0.55f);
    gl.DrawPixels(16, 16, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    gl.LogicOp(GL_EQUIV);
    gl.RasterPos2f(0.2f, 0.55f);
    gl.CopyPixels(4, 4, 20, 16, GL_COLOR);
    gl.Disable(GL_COLOR_LOGIC_OP);
    gl.LogicOp(GL_COPY);
}

static const Scene scenes[] = {
    {"primitives", scene_primitives, 2, 16, 0}, {"attribute_changes", scene_attribute_changes, 2, 0, 0}, {"matrices", scene_matrices, 2, 0, 0}, {"lighting", scene_lighting, 2, 0, 0},
    {"lighting_model", scene_lighting_model, 2, 0, 0}, {"materials", scene_materials, 2, 0, 0}, {"environments", scene_environments, 2, 0, 0}, {"combine", scene_combine, 2, 0, 0},
    {"multitexture", scene_multitexture, 2, 0, 0}, {"generation", scene_generation, 2, 0, 0}, {"fog", scene_fog, 2, 0, 0}, {"alpha", scene_alpha, 2, 0, 0}, {"arrays", scene_arrays, 2, 0, 0},
    {"array_textures", scene_array_textures, 2, 0, 0}, {"points", scene_points, 2, 40, 0}, {"secondary", scene_secondary, 2, 0, 0}, {"targets", scene_targets, 2, 0, 0}, {"programs", scene_programs, 2, 0, 0},
    {"queries", scene_queries, 2, 0, 0}, {"fragment_programs", scene_fragment_programs, 2, 0, 0}, {"vertex_programs", scene_vertex_programs, 2, 0, 0},
    {"alpha_programs", scene_alpha_programs, 2, 0, 0}, {"flat_programs", scene_flat_programs, 2, 0, 0}, {"two_sides", scene_two_sides, 2, 0, 0}, {"sprites", scene_sprites, 2, 0, 0}, {"lists", scene_lists, 2, 20, 0}, {"groups", scene_groups, 2, 0, 0}, {"attributes", scene_attributes, 2, 0, 0}, {"outlines", scene_outlines, 2, 6, 0},
    {"raster_positions", scene_raster_positions, 2, 0, 0}, {"bitmaps", scene_bitmaps, 2, 0, 0}, {"draw_pixels", scene_draw_pixels, 2, 0, 0}, {"depth_pixels", scene_depth_pixels, 2, 0, 0},
    {"stencil_pixels", scene_stencil_pixels, 2, 0, 0}, {"copy_pixels", scene_copy_pixels, 2, 0, 0}, {"pixel_transfer", scene_pixel_transfer, 2, 0, 0}, {"pixel_programs", scene_pixel_programs, 2, 0, 0},
    // (Where two sides meet either may be drawn last, and thin sides' corners are drawn or not.)
    {"wide_lines", scene_wide_lines, 2, 16, 1}, {"line_stipple", scene_line_stipple, 2, 0, 1}, {"smooth_lines", scene_smooth_lines, 2, 0, 1}, {"polygon_stipple", scene_polygon_stipple, 2, 0, 0},
    {"edge_flags", scene_edge_flags, 2, 6, 1}, {"polygon_modes", scene_polygon_modes, 2, 16, 1}, {"line_programs", scene_line_programs, 2, 0, 1},
    {"logic", scene_logic, 2, 0, 2}, {"ties", scene_ties, 2, 0, 0}, {"fog_floor", scene_fog_floor, 2, 0, 0}, {"vertex_arrays", scene_vertex_arrays, 2, 0, 0}, {"list_within", scene_list_within, 2, 0, 0}, {"old_formats", scene_old_formats, 2, 0, 0}, {"evaluators", scene_evaluators, 2, 0, 0}, {"render_modes", scene_render_modes, 2, 0, 0},
    {"assembly_vertex", scene_assembly_vertex, 2, 0, 0}, {"assembly_fragment", scene_assembly_fragment, 2, 0, 0}, {"assembly_textures", scene_assembly_textures, 2, 0, 0},
    {"assembly_state", scene_assembly_state, 2, 0, 0}, {"assembly_pairs", scene_assembly_pairs, 2, 0, 0},
};
#define SCENES (int)(sizeof scenes / sizeof scenes[0])

static CGLContextObj apple_context(void) {
    CGLPixelFormatAttribute wanted[] = {kCGLPFAAccelerated, kCGLPFAColorSize, 24, kCGLPFADepthSize, 24, kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_Legacy, 0};
    CGLPixelFormatObj format = NULL;
    CGLContextObj context = NULL;
    GLint count = 0;
    EXPECT(CGLChoosePixelFormat(wanted, &format, &count) == kCGLNoError && format);
    EXPECT(CGLCreateContext(format, NULL, &context) == kCGLNoError);
    CGLSetCurrentContext(context);
    void *library = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LAZY | RTLD_LOCAL);
    EXPECT(library);
#define FROM_APPLE(name) gl.name = (__typeof__(gl.name))dlsym(library, "gl" #name);
    COMMANDS(FROM_APPLE)
    return context;
}

static EGLDisplay display;
static EGLConfig config;

static EGLContext tezhip_context(void) {
    // A request of no version: what old programs make.
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, NULL);
    EXPECT(context != EGL_NO_CONTEXT);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));
#define FROM_TEZHIP(name) gl.name = (__typeof__(gl.name))eglGetProcAddress("gl" #name); EXPECT(gl.name);
    COMMANDS(FROM_TEZHIP)
    return context;
}

static void kept(GLsizei n, const GLuint *names) {}
static void kept_program(GLuint name) {}

// `how`: 0 the scene's commands, 1 a list of them called, 2 the commands as a list is compiled of them, 3 the commands after
// everything was pushed, set otherwise and popped.
static void draw(const Scene *scene, unsigned char *pixels, int how) {
    GLuint fb, color, depth;
    gl.GenTextures(1, &color);
    gl.BindTexture(GL_TEXTURE_2D, color);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIZE, SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    gl.BindTexture(GL_TEXTURE_2D, 0);
    gl.GenRenderbuffers(1, &depth);
    gl.BindRenderbuffer(GL_RENDERBUFFER, depth);
    gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, SIZE, SIZE);
    gl.GenFramebuffers(1, &fb);
    gl.BindFramebuffer(GL_FRAMEBUFFER, fb);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    EXPECT(gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    gl.Viewport(0, 0, SIZE, SIZE);
    gl.ClearColor(0.1f, 0.1f, 0.12f, 1);
    gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    listed = how == 1 || how == 2;
    if (how == 3) disturb();
    if (listed) {
        // (What the scene lets go of at its end the list has yet to draw with.)
        gl.DeleteTextures = kept;
        gl.DeleteBuffers = kept;
        gl.DeleteProgram = kept_program;
        gl.DeleteProgramsARB = kept;
        gl.NewList(1000, how == 1 ? GL_COMPILE : GL_COMPILE_AND_EXECUTE);
    }
    scene->draw();
    if (listed) gl.EndList();
    if (how == 1) gl.CallList(1000);
    gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
    gl.ReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    const GLenum error = gl.GetError();
    if (error) { fprintf(stderr, "%s: %s: GL error 0x%x\n", scene->name, tezhip ? "tezhip" : "apple", error); exit(1); }
}

static void save(const char *directory, const char *scene, const char *which, const unsigned char *pixels) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s-%s.ppm", directory, scene, which);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6 %d %d 255\n", SIZE, SIZE);
    for (int y = SIZE - 1; y >= 0; y--) for (int x = 0; x < SIZE; x++) fwrite(pixels + 4 * (y * SIZE + x), 1, 3, f);
    fclose(f);
}

int main(int argc, char **argv) {
    static unsigned char apple[SIZE * SIZE * 4], ours[SIZE * SIZE * 4];
    const char *only = argc > 1 && strcmp(argv[1], "all") ? argv[1] : NULL;
    int failed = 0;
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    EXPECT(eglBindAPI(EGL_OPENGL_API));
    EGLint count = 0;
    const EGLint wanted[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    for (int k = 0; k < SCENES; k++) {
        if (only && strcmp(only, scenes[k].name)) continue;
        tezhip = 0;
        CGLContextObj a = apple_context();
        draw(&scenes[k], apple, 0);
        CGLSetCurrentContext(NULL);
        CGLDestroyContext(a);
        tezhip = 1;
        // (A list cannot ask what its commands did, draw to a texture and then with it, or make lists.)
        const int alone = !strcmp(scenes[k].name, "queries") || !strcmp(scenes[k].name, "targets") || !strcmp(scenes[k].name, "lists") || !strcmp(scenes[k].name, "groups") ||
            !strcmp(scenes[k].name, "render_modes") || !strcmp(scenes[k].name, "list_within");
        for (int how = 0; how < 4; how++) {
        if (alone && (how == 1 || how == 2)) continue;
        static const char *const ways[4] = {"", " (list)", " (as compiled)", " (disturbed)"};
        EGLContext t = tezhip_context();
        if (k == 0) EXPECT(strstr((const char *)gl.GetString(GL_VERSION), "Compatibility Profile"));
        draw(&scenes[k], ours, how);
        float widths[2] = {0, 0};
        gl.GetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, widths);
        const int compared = !scenes[k].stage || (scenes[k].stage == 1 ? widths[1] > 1 : strstr((const char *)gl.GetString(GL_RENDERER), "Metal") != NULL);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, t);
        int most = 0, wrong = 0, drawn = 0, at = 0;
        for (int p = 0; p < SIZE * SIZE; p++) {
            int worst = 0;
            for (int j = 0; j < 4; j++) { int e = abs(apple[4 * p + j] - ours[4 * p + j]); if (e > worst) worst = e; }
            if (memcmp(apple + 4 * p, apple, 4)) drawn++;
            if (worst > most) { most = worst; at = p; }
            if (worst > scenes[k].tolerance) wrong++;
        }
        const int bad = (compared && wrong > scenes[k].edges) || (drawn == 0 && strcmp(scenes[k].name, "queries") && strcmp(scenes[k].name, "groups"));
        printf("%-18s%s %s: %d of %d drawn pixels differ by more than %d; the most is %d at (%d, %d): %d %d %d %d, not %d %d %d %d\n", scenes[k].name, ways[how], bad ? "FAILED" : compared ? "ok" : "not compared", wrong, drawn,
            scenes[k].tolerance, most, at % SIZE, at / SIZE, ours[4 * at], ours[4 * at + 1], ours[4 * at + 2], ours[4 * at + 3], apple[4 * at], apple[4 * at + 1], apple[4 * at + 2], apple[4 * at + 3]);
        fflush(stdout);
        if (bad) failed++;
        if (argc > 2) { save(argv[2], scenes[k].name, "apple", apple); save(argv[2], scenes[k].name, how == 0 ? "tezhip" : how == 1 ? "list" : how == 2 ? "compiled" : "disturbed", ours); }
        }
    }
    eglTerminate(display);
    return failed ? 1 : 0;
}
