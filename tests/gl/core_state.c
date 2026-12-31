// Tezhip's desktop core state: in a GL 3.3 core context, each
// draw buffer's color mask and blend enable (glColorMaski, glEnablei, glIsEnabledi, glGetBooleani_v) through draws and
// masked clears of two color slots; the sample mask resolved; depth clamp drawing what clipping drops; a clip distance
// enable cutting a quad; points sized by glPointSize until GL_PROGRAM_POINT_SIZE gives the shader's size; gl_PointCoord
// from either sprite origin; logic operations on every channel layout; and the taken-not-applied state (smoothing, seamless cube maps), the queries and
// the errors. An ES 3.0 context refuses the core capabilities.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d: GL error 0x%x\n", __FILE__, __LINE__, e); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d: GL error 0x%x, expected 0x%x\n", __FILE__, __LINE__, e, (wanted)); exit(1); } } while (0)
#define W 16
#define H 16
#define GL_DEPTH_CLAMP_ 0x864F
#define GL_SAMPLE_MASK_ 0x8E51
#define GL_SAMPLE_MASK_VALUE_ 0x8E52
#define GL_MAX_SAMPLE_MASK_WORDS_ 0x8E59
#define GL_PROGRAM_POINT_SIZE_ 0x8642
#define GL_CLIP_DISTANCE0_ 0x3000
#define GL_MAX_CLIP_DISTANCES_ 0x0D32
#define GL_POINT_SPRITE_COORD_ORIGIN_ 0x8CA0
#define GL_LOWER_LEFT_ 0x8CA1
#define GL_UPPER_LEFT_ 0x8CA2
#define GL_COLOR_LOGIC_OP_ 0x0BF2
#define GL_LOGIC_OP_MODE_ 0x0BF0
#define GL_XOR_ 0x1506
#define GL_MULTISAMPLE_ 0x809D
#define GL_TEXTURE_CUBE_MAP_SEAMLESS_ 0x884F
#define GL_LINE_SMOOTH_ 0x0B20
#define GL_POINT_SIZE_ 0x0B11
#define GL_FRAMEBUFFER_SRGB_ 0x8DB9
#define GL_UNPACK_SWAP_BYTES_ 0x0CF0
#define GL_PACK_SWAP_BYTES_ 0x0D00
#define GL_UNSIGNED_SHORT_4_4_4_4_ 0x8033
#define GL_POLYGON_MODE_ 0x0B40
#define GL_TEXTURE_LOD_BIAS_ 0x8501
#define GL_POINT_ 0x1B00
#define GL_LINE_ 0x1B01
#define GL_FILL_ 0x1B02
typedef void (*PolygonMode)(GLenum, GLenum);
typedef void (*BindFragDataLocationIndexed)(GLuint, GLuint, GLuint, const GLchar *);
typedef GLint (*GetFragDataIndex)(GLuint, const GLchar *);
#define GL_SRC1_COLOR_ 0x88F9
#define GL_ONE_MINUS_SRC1_COLOR_ 0x88FA
#define GL_MAX_DUAL_SOURCE_DRAW_BUFFERS_ 0x88FC

typedef void (*ColorMaski)(GLuint, GLboolean, GLboolean, GLboolean, GLboolean);
typedef void (*Enablei)(GLenum, GLuint);
typedef GLboolean (*IsEnabledi)(GLenum, GLuint);
typedef void (*GetBooleani_v)(GLenum, GLuint, GLboolean *);
typedef void (*SampleMaski)(GLuint, GLbitfield);
typedef void (*PointSize)(GLfloat);
typedef void (*PointParameteri)(GLenum, GLint);
typedef void (*LogicOp)(GLenum);

static ColorMaski color_maski;
static Enablei enablei, disablei;
static IsEnabledi is_enabledi;
static GetBooleani_v get_booleani_v;
static SampleMaski sample_maski;
static PointSize point_size;
static PointParameteri point_parameteri;
static LogicOp logic_op;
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
        if (!compiled) { char log[1024]; glGetShaderInfoLog(shader, sizeof log, NULL, log); fprintf(stderr, "%s\n", log); exit(1); }
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "corner");
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) { char log[1024]; glGetProgramInfoLog(program, sizeof log, NULL, log); fprintf(stderr, "%s\n", log); exit(1); }
    glUseProgram(program);
    z_location = glGetUniformLocation(program, "z");
    c_location = glGetUniformLocation(program, "c");
    return program;
}

static const char *quad_vs =
    "#version 330 core\n"
    "in vec2 corner;\n"
    "uniform float z;\n"
    "void main() { gl_Position = vec4(corner, z, 1.0); gl_ClipDistance[0] = corner.x; }\n";
static const char *quad_fs =
    "#version 330 core\n"
    "uniform vec4 c;\n"
    "layout(location = 0) out vec4 o0;\n"
    "layout(location = 1) out vec4 o1;\n"
    "void main() { o0 = c; o1 = c; }\n";

static uint32_t pixel_at(int x, int y) {
    uint32_t pixel = 0;
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel);
    return pixel;
}

static void quad(float z, float r, float g, float b, float a) {
    glUniform1f(z_location, z);
    glUniform4f(c_location, r, g, b, a);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static GLuint color_renderbuffer(int samples) {
    GLuint rb = 0;
    glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    if (samples) glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, W, H);
    else glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
    return rb;
}

// GL_FRAMEBUFFER_SRGB (off by default in core): an sRGB renderbuffer and an sRGB texture cleared and drawn at 0.5 store 0x80
// while it is off, the encoded value (0xbc) while it is on.
static void srgb_phase(void) {
    EXPECT(!glIsEnabled(GL_FRAMEBUFFER_SRGB_));
    GLuint fbs[2], rb = 0, tex = 0;
    glGenFramebuffers(2, fbs);
    glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_SRGB8_ALPHA8, W, H);
    glBindFramebuffer(GL_FRAMEBUFFER, fbs[0]);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindFramebuffer(GL_FRAMEBUFFER, fbs[1]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    for (int on = 0; on < 2; on++) {
        if (on) glEnable(GL_FRAMEBUFFER_SRGB_);
        int wanted = on ? 0xbc : 0x80;
        for (int f = 0; f < 2; f++) {
            glBindFramebuffer(GL_FRAMEBUFFER, fbs[f]);
            EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
            glClearColor(0.5f, 0.5f, 0.5f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            uint32_t p = pixel_at(2, 2);
            if ((int)(p & 0xff) < wanted - 1 || (int)(p & 0xff) > wanted + 1 || (p >> 24) != 0xff) {
                fprintf(stderr, "sRGB %s, %s cleared: %08x\n", on ? "on" : "off", f ? "texture" : "renderbuffer", p);
                exit(1);
            }
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            quad(0, 0.5f, 0.5f, 0.5f, 1);
            p = pixel_at(2, 2);
            if ((int)(p & 0xff) < wanted - 1 || (int)(p & 0xff) > wanted + 1) {
                fprintf(stderr, "sRGB %s, %s drawn: %08x\n", on ? "on" : "off", f ? "texture" : "renderbuffer", p);
                exit(1);
            }
        }
    }
    glDisable(GL_FRAMEBUFFER_SRGB_);
    GLint encoding = 0;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING, &encoding);
    EXPECT(encoding == GL_SRGB);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    NO_ERROR();
}

// Pixels of the default framebuffer lit (not the clear color's black).
static int lit_pixels(void) {
    static uint32_t pixels[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    int lit = 0;
    for (int k = 0; k < W * H; k++) if ((pixels[k] & 0xffffff) != 0) lit++;
    return lit;
}

// Polygon modes: a quad in a 12-pixel viewport filled, drawn as its edges (the interior unlit), drawn as its corners; a
// masked clear in line mode still fills.
static void polygon_phase(void) {
    PolygonMode polygon_mode = (PolygonMode)eglGetProcAddress("glPolygonMode");
    EXPECT(polygon_mode != NULL);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(2, 2, 12, 12);
    glClearColor(0, 0, 0, 1);
    int counts[3];
    const GLenum modes[3] = {GL_FILL_, GL_LINE_, GL_POINT_};
    for (int k = 0; k < 3; k++) {
        polygon_mode(GL_FRONT_AND_BACK, modes[k]);
        glClear(GL_COLOR_BUFFER_BIT);
        quad(0, 1, 1, 1, 1);
        counts[k] = lit_pixels();
        // Off the strip's shared edge, inside the quad.
        uint32_t inside = pixel_at(5, 5);
        if (k == 0) EXPECT(inside == 0xffffffffu);
        else EXPECT(inside == 0xff000000u);
    }
    if (!(counts[0] == 144 && counts[1] > 30 && counts[1] < 100 && counts[2] > 0 && counts[2] <= 16)) {
        fprintf(stderr, "polygon modes lit %d, %d, %d pixels\n", counts[0], counts[1], counts[2]);
        exit(1);
    }
    GLint modes_now[2] = {0, 0};
    glGetIntegerv(GL_POLYGON_MODE_, modes_now);
    EXPECT(modes_now[0] == GL_POINT_ && modes_now[1] == GL_POINT_);
    // A clear drawn (masked) in line mode fills.
    polygon_mode(GL_FRONT_AND_BACK, GL_LINE_);
    glViewport(0, 0, W, H);
    glClearColor(1, 1, 1, 1);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    EXPECT(lit_pixels() == W * H);
    polygon_mode(GL_FRONT, GL_LINE_);
    ERROR_IS(GL_INVALID_ENUM);
    polygon_mode(GL_FRONT_AND_BACK, GL_FRONT);
    ERROR_IS(GL_INVALID_ENUM);
    polygon_mode(GL_FRONT_AND_BACK, GL_FILL_);
    NO_ERROR();
}

// A program of the quad's vertex stage and `fs`, linked after `before` (bindings) runs on it.
static GLuint quad_program(const char *fs, void (*before)(GLuint)) {
    const char *texts[2] = {quad_vs, fs};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        GLint compiled = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (!compiled) { char log[1024]; glGetShaderInfoLog(shader, sizeof log, NULL, log); fprintf(stderr, "%s\n", log); exit(1); }
        glAttachShader(program, shader);
    }
    glBindAttribLocation(program, 0, "corner");
    if (before) before(program);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) { char log[1024]; glGetProgramInfoLog(program, sizeof log, NULL, log); fprintf(stderr, "%s\n", log); exit(1); }
    glUseProgram(program);
    z_location = glGetUniformLocation(program, "z");
    c_location = glGetUniformLocation(program, "c");
    return program;
}

static BindFragDataLocationIndexed bind_indexed;

static void bind_sources(GLuint program) {
    bind_indexed(program, 0, 0, "first");
    bind_indexed(program, 0, 1, "second");
}

// Dual-source blending: (0.25, 0.5, 0.75) weighted by a second source of (1, 0.5, 0) over black is (0.25, 0.25, 0), the
// sources placed by layout(index) and by glBindFragDataLocationIndexed; SRC1 factors with no second source draw.
static void dual_phase(void) {
    bind_indexed = (BindFragDataLocationIndexed)eglGetProcAddress("glBindFragDataLocationIndexed");
    GetFragDataIndex get_index = (GetFragDataIndex)eglGetProcAddress("glGetFragDataIndex");
    EXPECT(bind_indexed && get_index);
    GLint most = 0;
    glGetIntegerv(GL_MAX_DUAL_SOURCE_DRAW_BUFFERS_, &most);
    EXPECT(most == 1);
    const char *layout_fs =
        "#version 330 core\nuniform vec4 c;\nlayout(location = 0, index = 0) out vec4 first;\nlayout(location = 0, index = 1) out vec4 second;\n"
        "void main() { first = vec4(0.25, 0.5, 0.75, 1.0); second = vec4(1.0, 0.5, 0.0, 0.5); }\n";
    const char *bound_fs =
        "#version 330 core\nuniform vec4 c;\nout vec4 first;\nout vec4 second;\n"
        "void main() { first = vec4(0.25, 0.5, 0.75, 1.0); second = vec4(1.0, 0.5, 0.0, 0.5); }\n";
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, W, H);
    glEnable(GL_BLEND);
    for (int k = 0; k < 2; k++) {
        GLuint program = quad_program(k == 0 ? layout_fs : bound_fs, k == 0 ? NULL : bind_sources);
        EXPECT(get_index(program, "second") == 1 && get_index(program, "first") == 0 && glGetFragDataLocation(program, "second") == 0);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glBlendFunc(GL_SRC1_COLOR_, GL_ONE_MINUS_SRC1_COLOR_);
        quad(0, 0, 0, 0, 0);
        uint32_t p = pixel_at(4, 4);
        int r = p & 0xff, g = (p >> 8) & 0xff, b = (p >> 16) & 0xff;
        if (r < 0x3e || r > 0x42 || g < 0x3e || g > 0x42 || b > 1) { fprintf(stderr, "dual-source %d: %08x\n", k, p); exit(1); }
    }
    // A program without a second source under the SRC1 factors: drawn (the destination kept).
    program_of(quad_vs, quad_fs);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    quad(0, 1, 1, 1, 1);
    NO_ERROR();
    glDisable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ZERO);
    GLuint program = glCreateProgram();
    bind_indexed(program, 1, 1, "second");
    ERROR_IS(GL_INVALID_VALUE);
    bind_indexed(program, 0, 2, "second");
    ERROR_IS(GL_INVALID_VALUE);
    bind_indexed(program, 0, 1, "gl_second");
    ERROR_IS(GL_INVALID_OPERATION);
    glDeleteProgram(program);
    NO_ERROR();
}

// The GLSL side: uniforms' initializers as their values until set (read back and drawn); gl_FragCoord with origin_upper_left
// (and pixel_center_integer) counting rows down from the top of a 16-row surface and an 8-row framebuffer.
static void glsl_phase(void) {
    const char *defaults_fs =
        "#version 330 core\nuniform vec4 c;\nuniform vec4 tint = vec4(0.25, 0.5, 0.75, 1.0);\nuniform float scale[2] = float[2](0.5, 1.0);\n"
        "uniform mat2 m = mat2(1.0, 2.0, 3.0, 4.0);\nlayout(location = 0) out vec4 o;\n"
        "void main() { o = tint * scale[1] * (m[1][1] - 3.0); }\n";
    GLuint program = quad_program(defaults_fs, NULL);
    GLfloat values[4] = {0, 0, 0, 0};
    glGetUniformfv(program, glGetUniformLocation(program, "tint"), values);
    EXPECT(values[0] == 0.25f && values[1] == 0.5f && values[2] == 0.75f && values[3] == 1.0f);
    glGetUniformfv(program, glGetUniformLocation(program, "scale[0]"), values);
    EXPECT(values[0] == 0.5f);
    glGetUniformfv(program, glGetUniformLocation(program, "m"), values);
    EXPECT(values[0] == 1 && values[1] == 2 && values[2] == 3 && values[3] == 4);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, W, H);
    quad(0, 0, 0, 0, 0);
    uint32_t p = pixel_at(3, 3);
    if ((p & 0xff) < 0x3f || (p & 0xff) > 0x41 || ((p >> 8) & 0xff) < 0x7f || ((p >> 8) & 0xff) > 0x81) { fprintf(stderr, "defaults drew %08x\n", p); exit(1); }
    // origin_upper_left: rows with y < 4 from the top red.
    const char *upper_fs =
        "#version 330 core\nuniform vec4 c;\nlayout(origin_upper_left) in vec4 gl_FragCoord;\nlayout(location = 0) out vec4 o;\n"
        "void main() { o = vec4(gl_FragCoord.y < 4.0 ? 1.0 : 0.0, 0.0, 0.0, 1.0); }\n";
    const char *integer_fs =
        "#version 330 core\nuniform vec4 c;\nlayout(origin_upper_left, pixel_center_integer) in vec4 gl_FragCoord;\nlayout(location = 0) out vec4 o;\n"
        "void main() { o = vec4(gl_FragCoord.y == 0.0 ? 1.0 : 0.0, 0.0, 0.0, 1.0); }\n";
    GLuint fb = 0, rb = 0;
    glGenFramebuffers(1, &fb);
    glGenRenderbuffers(1, &rb);
    glBindRenderbuffer(GL_RENDERBUFFER, rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, 8);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
    for (int target = 0; target < 2; target++) {
        int rows = target == 0 ? H : 8;
        glBindFramebuffer(GL_FRAMEBUFFER, target == 0 ? 0 : fb);
        glViewport(0, 0, W, rows);
        quad_program(upper_fs, NULL);
        quad(0, 0, 0, 0, 0);
        EXPECT(pixel_at(2, rows - 1) == 0xff0000ffu && pixel_at(2, rows - 4) == 0xff0000ffu && pixel_at(2, rows - 5) == 0xff000000u &&
            pixel_at(2, 0) == 0xff000000u);
        quad_program(integer_fs, NULL);
        quad(0, 0, 0, 0, 0);
        EXPECT(pixel_at(2, rows - 1) == 0xff0000ffu && pixel_at(2, rows - 2) == 0xff000000u);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, W, H);
    NO_ERROR();
    // An interface array of one element (Metal's fragment input once read it as a plain vector and failed to compile).
    const char *one_vs = "#version 330 core\nin vec2 corner;\nuniform float z;\nout vec4 v[1];\n"
        "void main() { v[0] = vec4(0.0, 1.0, 0.0, 1.0); gl_Position = vec4(corner, z, 1.0); }\n";
    const char *one_fs = "#version 330 core\nin vec4 v[1];\nlayout(location = 0) out vec4 o;\nvoid main() { o = v[0]; }\n";
    program_of(one_vs, one_fs);
    quad(0, 0, 0, 0, 0);
    EXPECT(pixel_at(3, 3) == 0xff00ff00u);
    NO_ERROR();
}

// LOD bias: a texture of two levels (red, green) sampled at level 0's scale reads level 1 under a bias of 1 (implicitly, by
// textureLod and by textureGrad), and level 0 again with a sampler object of bias 0 bound.
static void lod_bias_phase(void) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    static uint32_t red[16 * 16], green[8 * 8];
    for (int k = 0; k < 16 * 16; k++) red[k] = 0xff0000ffu;
    for (int k = 0; k < 8 * 8; k++) green[k] = 0xff00ff00u;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, red);
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, green);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    const char *lookups[3] = {
        "#version 330 core\nuniform vec4 c;\nuniform sampler2D s;\nlayout(location = 0) out vec4 o;\n"
        "void main() { o = texture(s, gl_FragCoord.xy / 16.0); }\n",
        "#version 330 core\nuniform vec4 c;\nuniform sampler2D s;\nlayout(location = 0) out vec4 o;\n"
        "void main() { o = textureLod(s, gl_FragCoord.xy / 16.0, 0.0); }\n",
        "#version 330 core\nuniform vec4 c;\nuniform sampler2D s;\nlayout(location = 0) out vec4 o;\n"
        "void main() { vec2 uv = gl_FragCoord.xy / 16.0; o = textureGrad(s, uv, dFdx(uv), dFdy(uv)); }\n"};
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, W, H);
    GLuint sampler = 0;
    glGenSamplers(1, &sampler);
    glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (int k = 0; k < 3; k++) {
        quad_program(lookups[k], NULL);
        for (int round = 0; round < 3; round++) {
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS_, round == 0 ? 0.0f : 1.0f);
            if (round == 2) glBindSampler(0, sampler);
            quad(0, 0, 0, 0, 0);
            uint32_t p = pixel_at(5, 5);
            uint32_t wanted = round == 1 ? 0xff00ff00u : 0xff0000ffu;
            if (p != wanted) { fprintf(stderr, "LOD bias lookup %d round %d: %08x\n", k, round, p); exit(1); }
            glBindSampler(0, 0);
        }
    }
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS_, 0);
    NO_ERROR();
}

// Core's byte orders: a 4-4-4-4 texel uploaded with its bytes swapped, a float read with its bytes swapped.
static void byte_order_phase(void) {
    GLuint tex = 0, fb = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    const uint16_t texel = 0x1234;
    glPixelStorei(GL_UNPACK_SWAP_BYTES_, 1);
    GLint value = 0;
    glGetIntegerv(GL_UNPACK_SWAP_BYTES_, &value);
    EXPECT(value == 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA4, 1, 1, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4_, &texel);
    glPixelStorei(GL_UNPACK_SWAP_BYTES_, 0);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    // Stored as 0x3412: red 3, green 4, blue 1, alpha 2.
    uint32_t p = pixel_at(0, 0);
    if (p != 0x22114433u) { fprintf(stderr, "swapped upload read %08x\n", p); exit(1); }
    float plain = 0, swapped = 0;
    glReadPixels(0, 0, 1, 1, GL_RED, GL_FLOAT, &plain);
    glPixelStorei(GL_PACK_SWAP_BYTES_, 1);
    glReadPixels(0, 0, 1, 1, GL_RED, GL_FLOAT, &swapped);
    glPixelStorei(GL_PACK_SWAP_BYTES_, 0);
    uint32_t a = 0, b = 0;
    memcpy(&a, &plain, 4);
    memcpy(&b, &swapped, 4);
    EXPECT(a != 0 && b == __builtin_bswap32(a));
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    NO_ERROR();
}

static void logic_phase(void);

static void core_phase(void) {
    GLuint vao = 0, buffer = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    static const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);
    program_of(quad_vs, quad_fs);
    glViewport(0, 0, W, H);

    // Two color slots.
    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_renderbuffer(0));
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_RENDERBUFFER, color_renderbuffer(0));
    const GLenum both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2, both);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);

    // Buffer 1 takes red alone: a white quad is white in slot 0, red in slot 1.
    color_maski(1, GL_TRUE, GL_FALSE, GL_FALSE, GL_FALSE);
    GLboolean mask[4] = {9, 9, 9, 9};
    get_booleani_v(GL_COLOR_WRITEMASK, 1, mask);
    EXPECT(mask[0] == 1 && mask[1] == 0 && mask[2] == 0 && mask[3] == 0);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    EXPECT(mask[0] == 1 && mask[1] == 1 && mask[2] == 1 && mask[3] == 1);
    quad(0, 1, 1, 1, 1);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    EXPECT(pixel_at(3, 3) == 0xffffffffu);
    glReadBuffer(GL_COLOR_ATTACHMENT1);
    EXPECT(pixel_at(3, 3) == 0x000000ffu);
    // A clear through the masks: slot 0 green, slot 1's red alone cleared to 0 (its other channels kept).
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    EXPECT(pixel_at(3, 3) == 0xff00ff00u);
    glReadBuffer(GL_COLOR_ATTACHMENT1);
    EXPECT(pixel_at(3, 3) == 0x00000000u);
    // glClearBuffer of slot 1 through its mask.
    const GLfloat half[4] = {0.502f, 0.502f, 0.502f, 0.502f};
    glClearBufferfv(GL_COLOR, 1, half);
    EXPECT(pixel_at(3, 3) == 0x00000080u);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    get_booleani_v(GL_COLOR_WRITEMASK, 1, mask);
    EXPECT(mask[1] == 1);

    // Buffer 1 blends (one, one), buffer 0 does not: a quad of 0.25 twice is 0.25 there and 0.5 in slot 1.
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glBlendFunc(GL_ONE, GL_ONE);
    enablei(GL_BLEND, 1);
    EXPECT(is_enabledi(GL_BLEND, 1) && !is_enabledi(GL_BLEND, 0) && !glIsEnabled(GL_BLEND));
    quad(0, 0.25f, 0.25f, 0.25f, 0.25f);
    quad(0, 0.25f, 0.25f, 0.25f, 0.25f);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    EXPECT((pixel_at(3, 3) & 0xff) == 0x40);
    glReadBuffer(GL_COLOR_ATTACHMENT1);
    EXPECT((pixel_at(3, 3) & 0xff) == 0x80);
    glEnable(GL_BLEND);
    EXPECT(is_enabledi(GL_BLEND, 0) && is_enabledi(GL_BLEND, 7));
    disablei(GL_BLEND, 0);
    EXPECT(!glIsEnabled(GL_BLEND));
    glDisable(GL_BLEND);
    EXPECT(!is_enabledi(GL_BLEND, 1));
    NO_ERROR();

    // The sample mask: two of four samples covered, resolved to half the color.
    GLuint ms_fb = 0, resolved = 0;
    glGenFramebuffers(1, &ms_fb);
    glBindFramebuffer(GL_FRAMEBUFFER, ms_fb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_renderbuffer(4));
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SAMPLE_MASK_);
    sample_maski(0, 0x3);
    GLint value = 0;
    glGetIntegeri_v(GL_SAMPLE_MASK_VALUE_, 0, &value);
    EXPECT(value == 3);
    quad(0, 1, 1, 1, 1);
    glDisable(GL_SAMPLE_MASK_);
    glGenFramebuffers(1, &resolved);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved);
    glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_renderbuffer(0));
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, resolved);
    uint32_t p = pixel_at(5, 5);
    if (!((p & 0xff) >= 0x7c && (p & 0xff) <= 0x84)) { fprintf(stderr, "sample mask resolved to %08x\n", p); exit(1); }
    NO_ERROR();

    // Depth clamp: a quad past the far plane is clipped away, and drawn with depth clamped.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    quad(1.5f, 1, 0, 0, 1);
    EXPECT(pixel_at(8, 8) == 0xff000000u);
    glEnable(GL_DEPTH_CLAMP_);
    quad(1.5f, 1, 0, 0, 1);
    EXPECT(pixel_at(8, 8) == 0xff0000ffu);
    glDisable(GL_DEPTH_CLAMP_);

    // A clip distance enabled: the quad's left half (x < 0) cut.
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_CLIP_DISTANCE0_);
    quad(0, 0, 1, 0, 1);
    EXPECT(pixel_at(2, 8) == 0xff000000u && pixel_at(13, 8) == 0xff00ff00u);
    glDisable(GL_CLIP_DISTANCE0_);
    quad(0, 0, 1, 0, 1);
    EXPECT(pixel_at(2, 8) == 0xff00ff00u);
    glGetIntegerv(GL_MAX_CLIP_DISTANCES_, &value);
    EXPECT(value == 8);
    NO_ERROR();

    // A fragment stage reading gl_ClipDistance: the enabled distances' interpolated values. Distances 1 and 2 enabled
    // (written out as the first and second), 0 (-1 everywhere) not: red 0.25 from distance 1, green (y + 1) / 2 from
    // distance 2 = y + 2. With none enabled, the plain variant reads zeros (GL leaves them undefined).
    program_of("#version 330 core\nin vec2 corner;\nvoid main() { gl_Position = vec4(corner, 0.0, 1.0);\n"
               "    gl_ClipDistance[0] = -1.0; gl_ClipDistance[1] = 0.25; gl_ClipDistance[2] = corner.y + 2.0; }\n",
               "#version 330 core\nout vec4 o;\nvoid main() { o = vec4(gl_ClipDistance[1], (gl_ClipDistance[2] - 1.0) / 2.0, 0.0, 1.0); }\n");
    for (int round = 0; round < 2; round++) {
        if (round == 0) { glEnable(GL_CLIP_DISTANCE0_ + 1); glEnable(GL_CLIP_DISTANCE0_ + 2); }
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        for (int y = 0; y < H; y += 5) {
            const uint32_t pixel = pixel_at(7, y);
            const int red = pixel & 0xff, green = (pixel >> 8) & 0xff, want_green = (int)((y + 0.5f) / H * 255.0f + 0.5f);
            if (abs(red - (round == 0 ? 64 : 0)) > 1 || abs(green - (round == 0 ? want_green : 0)) > 2 || (pixel >> 24) != 0xff) {
                fprintf(stderr, "round %d: clip distances read at (7, %d) as %08x\n", round, y, pixel);
                exit(1);
            }
        }
        glDisable(GL_CLIP_DISTANCE0_ + 1);
        glDisable(GL_CLIP_DISTANCE0_ + 2);
    }
    NO_ERROR();

    // Points: glPointSize's 4 until GL_PROGRAM_POINT_SIZE takes the shader's 8; gl_PointCoord's t from either origin.
    const char *point_vs =
        "#version 330 core\nin vec2 corner;\nvoid main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); gl_PointSize = 8.0; }\n";
    const char *point_fs =
        "#version 330 core\nout vec4 o;\nvoid main() { o = vec4(1.0, gl_PointCoord.y, 0.0, 1.0); }\n";
    program_of(point_vs, point_fs);
    point_size(4.0f);
    for (int round = 0; round < 3; round++) {
        if (round == 1) glEnable(GL_PROGRAM_POINT_SIZE_);
        if (round == 2) point_parameteri(GL_POINT_SPRITE_COORD_ORIGIN_, GL_LOWER_LEFT_);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_POINTS, 0, 1);
        static uint32_t pixels[W * H];
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        int covered = 0, top_green = -1, bottom_green = -1;
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                if ((pixels[y * W + x] & 0xff) != 0xff) continue;
                covered++;
                // GL's rows from the bottom: the point's top row last.
                int green = (pixels[y * W + x] >> 8) & 0xff;
                if (bottom_green < 0) bottom_green = green;
                top_green = green;
            }
        }
        int wanted = round == 0 ? 16 : 64;
        if (covered != wanted) { fprintf(stderr, "round %d: %d pixels covered, %d wanted\n", round, covered, wanted); exit(1); }
        // Upper left: t grows downward (the top row smallest); lower left: upward.
        if (round < 2) EXPECT(top_green < bottom_green);
        else EXPECT(top_green > bottom_green);
    }
    point_parameteri(GL_POINT_SPRITE_COORD_ORIGIN_, GL_UPPER_LEFT_);
    glDisable(GL_PROGRAM_POINT_SIZE_);
    point_size(2.5f);
    GLfloat size = 0;
    glGetFloatv(GL_POINT_SIZE_, &size);
    EXPECT(size == 2.5f);
    NO_ERROR();

    // State taken and read back, not applied; the defaults.
    EXPECT(glIsEnabled(GL_MULTISAMPLE_));
    glEnable(GL_COLOR_LOGIC_OP_);
    logic_op(GL_XOR_);
    glGetIntegerv(GL_LOGIC_OP_MODE_, &value);
    EXPECT(value == GL_XOR_ && glIsEnabled(GL_COLOR_LOGIC_OP_));
    glDisable(GL_COLOR_LOGIC_OP_);
    logic_op(0x1503);  // GL_COPY
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS_);
    glEnable(GL_LINE_SMOOTH_);
    EXPECT(glIsEnabled(GL_TEXTURE_CUBE_MAP_SEAMLESS_) && glIsEnabled(GL_LINE_SMOOTH_));
    glGetIntegerv(GL_MAX_SAMPLE_MASK_WORDS_, &value);
    EXPECT(value == 1);
    NO_ERROR();

    color_maski(8, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    ERROR_IS(GL_INVALID_VALUE);
    enablei(GL_DEPTH_TEST, 0);
    ERROR_IS(GL_INVALID_ENUM);
    enablei(GL_BLEND, 8);
    ERROR_IS(GL_INVALID_VALUE);
    sample_maski(1, 1);
    ERROR_IS(GL_INVALID_VALUE);
    point_size(0);
    ERROR_IS(GL_INVALID_VALUE);
    point_parameteri(GL_POINT_SPRITE_COORD_ORIGIN_, GL_XOR_);
    ERROR_IS(GL_INVALID_ENUM);
    logic_op(0x1234);
    ERROR_IS(GL_INVALID_ENUM);
    get_booleani_v(GL_COLOR_WRITEMASK, 8, mask);
    ERROR_IS(GL_INVALID_VALUE);
    program_of(quad_vs, quad_fs);
    srgb_phase();
    byte_order_phase();
    polygon_phase();
    dual_phase();
    glsl_phase();
    lod_bias_phase();
    logic_phase();
}

// Operation `op` (from GL_CLEAR) of the bits `s` and `d`.
static uint32_t logic_of(int op, uint32_t s, uint32_t d) {
    switch (op) {
        case 0: return 0;
        case 1: return s & d;
        case 2: return s & ~d;
        case 3: return s;
        case 4: return ~s & d;
        case 5: return d;
        case 6: return s ^ d;
        case 7: return s | d;
        case 8: return ~(s | d);
        case 9: return ~(s ^ d);
        case 10: return ~d;
        case 11: return s | ~d;
        case 12: return ~s;
        case 13: return ~s | d;
        case 14: return ~(s & d);
        default: return ~0u;
    }
}

// glLogicOp: each operation on each channel layout, a source and a destination of known bits, blending enabled and off all the
// same; the source alone on host Vulkan (a recorded deviation). Then a color buffer the operation applies to beside a
// floating-point one and an sRGB one it does not.
static void logic_phase(void) {
    static const struct { GLenum internal, format, type; int bits[4]; int kind; } layouts[] = {
        {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, {8, 8, 8, 8}, 0}, {GL_R8, GL_RED, GL_UNSIGNED_BYTE, {8}, 0}, {GL_RG8, GL_RG, GL_UNSIGNED_BYTE, {8, 8}, 0},
        {0x805B /* GL_RGBA16 */, GL_RGBA, GL_UNSIGNED_SHORT, {16, 16, 16, 16}, 0}, {GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, {10, 10, 10, 2}, 0},
        {GL_RGBA4, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, {4, 4, 4, 4}, 0}, {GL_RGB5_A1, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, {5, 5, 5, 1}, 0},
        {GL_RGB565, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, {5, 6, 5}, 0}, {GL_RGBA8UI, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, {8, 8, 8, 8}, 1},
        {GL_RGBA16UI, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, {16, 16, 16, 16}, 1}, {GL_RGBA32UI, GL_RGBA_INTEGER, GL_UNSIGNED_INT, {32, 32, 32, 32}, 1},
        {GL_RGBA8I, GL_RGBA_INTEGER, GL_BYTE, {8, 8, 8, 8}, 2}, {GL_R32I, GL_RED_INTEGER, GL_INT, {32}, 2}};
    const int applied = strstr((const char *)glGetString(GL_RENDERER), "Metal") != NULL;
    GLuint programs[3];
    programs[0] = quad_program("#version 330 core\nuniform vec4 c;\nout vec4 o;\nvoid main() { o = c; }\n", NULL);
    programs[1] = quad_program("#version 330 core\nuniform vec4 c;\nuniform uvec4 u;\nout uvec4 o;\nvoid main() { o = u; }\n", NULL);
    programs[2] = quad_program("#version 330 core\nuniform vec4 c;\nuniform ivec4 u;\nout ivec4 o;\nvoid main() { o = u; }\n", NULL);
    GLuint fb = 0, tex[3] = {0, 0, 0};
    glGenFramebuffers(1, &fb);
    glGenTextures(3, tex);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glViewport(0, 0, W, H);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    for (unsigned k = 0; k < sizeof layouts / sizeof *layouts; k++) {
        const int kind = layouts[k].kind;
        glBindTexture(GL_TEXTURE_2D, tex[0]);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)layouts[k].internal, W, H, 0, layouts[k].format, layouts[k].type, NULL);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[0], 0);
        EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        glUseProgram(programs[kind]);
        z_location = glGetUniformLocation(programs[kind], "z");
        // Each channel's source and destination: bits alike and apart in both.
        uint32_t s[4], d[4], most[4];
        for (int c = 0; c < 4; c++) {
            most[c] = layouts[k].bits[c] == 0 ? 0 : layouts[k].bits[c] == 32 ? ~0u : (1u << layouts[k].bits[c]) - 1;
            s[c] = (0xC53A96A5u >> c) & most[c];
            d[c] = (0x5CA36993u >> c) & most[c];
        }
        for (int op = 0; op < 16; op++) {
            glUniform1f(z_location, 0);
            if (kind == 0) {
                glClearColor((float)d[0] / (float)(most[0] ? most[0] : 1), (float)d[1] / (float)(most[1] ? most[1] : 1), (float)d[2] / (float)(most[2] ? most[2] : 1), (float)d[3] / (float)(most[3] ? most[3] : 1));
                glClear(GL_COLOR_BUFFER_BIT);
                glUniform4f(glGetUniformLocation(programs[0], "c"), (float)s[0] / (float)(most[0] ? most[0] : 1), (float)s[1] / (float)(most[1] ? most[1] : 1),
                    (float)s[2] / (float)(most[2] ? most[2] : 1), (float)s[3] / (float)(most[3] ? most[3] : 1));
            } else {
                GLint si[4], di[4];
                for (int c = 0; c < 4; c++) {
                    const int up = kind == 2 ? 32 - (layouts[k].bits[c] ? layouts[k].bits[c] : 32) : 0;
                    si[c] = kind == 2 ? (GLint)(s[c] << up) >> up : (GLint)s[c];
                    di[c] = kind == 2 ? (GLint)(d[c] << up) >> up : (GLint)d[c];
                }
                if (kind == 1) { glClearBufferuiv(GL_COLOR, 0, (const GLuint *)di); glUniform4uiv(glGetUniformLocation(programs[1], "u"), 1, (const GLuint *)si); }
                else { glClearBufferiv(GL_COLOR, 0, di); glUniform4iv(glGetUniformLocation(programs[2], "u"), 1, si); }
            }
            logic_op((GLenum)(0x1500 + op));
            glEnable(GL_COLOR_LOGIC_OP_);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glDisable(GL_COLOR_LOGIC_OP_);
            uint32_t got[4] = {0, 0, 0, 0};
            unsigned char raw[16] = {0};
            glReadPixels(3, 3, 1, 1, layouts[k].format, layouts[k].type, raw);
            NO_ERROR();
            uint32_t word = 0;
            memcpy(&word, raw, 4);
            for (int c = 0; c < 4; c++) {
                if (!most[c]) continue;
                switch (layouts[k].type) {
                    case GL_UNSIGNED_INT_2_10_10_10_REV: got[c] = (word >> (10 * c)) & most[c]; break;
                    case GL_UNSIGNED_SHORT_4_4_4_4: got[c] = (word >> (12 - 4 * c)) & 15; break;
                    case GL_UNSIGNED_SHORT_5_5_5_1: got[c] = c == 3 ? word & 1 : (word >> (11 - 5 * c)) & 31; break;
                    case GL_UNSIGNED_SHORT_5_6_5: got[c] = (word >> (c == 0 ? 11 : c == 1 ? 5 : 0)) & most[c]; break;
                    default: memcpy(&got[c], raw + c * layouts[k].bits[c] / 8, (size_t)layouts[k].bits[c] / 8);
                }
                const uint32_t wanted = (applied ? logic_of(op, s[c], d[c]) : s[c]) & most[c];
                if (got[c] != wanted) { fprintf(stderr, "logic op %d on %04x, channel %d: %x, not %x\n", op, layouts[k].internal, c, got[c], wanted); exit(1); }
            }
        }
    }
    glDisable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ZERO);
    // Three color buffers of one draw: RGBA8's bits inverted, the floating-point one and the sRGB one (sRGB writes on) given
    // the source.
    quad_program("#version 330 core\nuniform vec4 c;\nlayout(location = 0) out vec4 o0;\nlayout(location = 1) out vec4 o1;\nlayout(location = 2) out vec4 o2;\n"
        "void main() { o0 = c; o1 = c; o2 = c; }\n", NULL);
    const GLenum internals[3] = {GL_RGBA16F, GL_RGBA8, GL_SRGB8_ALPHA8}, buffers[3] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT0 + 1, GL_COLOR_ATTACHMENT0 + 2};
    for (int k = 0; k < 3; k++) {
        glBindTexture(GL_TEXTURE_2D, tex[k]);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internals[k], W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glFramebufferTexture2D(GL_FRAMEBUFFER, buffers[k], GL_TEXTURE_2D, tex[k], 0);
    }
    glDrawBuffers(3, buffers);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glEnable(GL_FRAMEBUFFER_SRGB_);
    glClearColor(0.2f, 0.4f, 0.6f, 0.8f);
    glClear(GL_COLOR_BUFFER_BIT);
    logic_op(0x150A);  // GL_INVERT
    glEnable(GL_COLOR_LOGIC_OP_);
    quad(0, 1, 0, 1, 0);
    glDisable(GL_COLOR_LOGIC_OP_);
    for (int k = 0; k < 3; k++) {
        glReadBuffer(buffers[k]);
        const uint32_t wanted = k == 1 && applied ? 0x336699ccu : 0x00ff00ffu;
        const uint32_t got = pixel_at(4, 4);
        if (got != wanted) { fprintf(stderr, "logic op, color buffer %d: %08x, not %08x\n", k, got, wanted); exit(1); }
    }
    glDisable(GL_FRAMEBUFFER_SRGB_);
    // Overlapping quads of one draw command each see the one before: two exclusive ors leave the pixels as they were.
    glReadBuffer(buffers[1]);
    glDrawBuffers(2, (const GLenum[]){GL_NONE, buffers[1]});
    glClear(GL_COLOR_BUFFER_BIT);
    logic_op(GL_XOR_);
    glEnable(GL_COLOR_LOGIC_OP_);
    quad(0, 1, 0.5f, 0.25f, 1);
    const uint32_t once = pixel_at(4, 4);
    quad(0, 1, 0.5f, 0.25f, 1);
    const uint32_t twice = pixel_at(4, 4);
    if (applied && (once != 0x33d9e6ccu || twice != 0xcc996633u)) { fprintf(stderr, "exclusive or once: %08x, twice: %08x\n", once, twice); exit(1); }
    // A masked clear is not combined.
    glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_TRUE);
    glClearColor(1, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (applied) EXPECT(pixel_at(4, 4) == 0xff0066ffu);
    glDisable(GL_COLOR_LOGIC_OP_);
    logic_op(0x1503);
    // Color buffers with and without alpha cleared at once (whole, then a rectangle, then one buffer): each keeps its own.
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, W, H, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
    glDrawBuffers(2, buffers);
    for (int way = 0; way < 3; way++) {
        glClearColor(0.2f, 0.4f, 0.6f, 0.2f * (float)(way + 1));
        if (way == 1) { glEnable(GL_SCISSOR_TEST); glScissor(2, 2, 8, 8); }
        if (way == 2) { const GLfloat v[4] = {0.2f, 0.4f, 0.6f, 0.6f}; glClearBufferfv(GL_COLOR, 0, v); glClearBufferfv(GL_COLOR, 1, v); }
        else glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        glReadBuffer(buffers[0]);
        EXPECT(pixel_at(4, 4) == 0xff996633u);
        glReadBuffer(buffers[1]);
        EXPECT(pixel_at(4, 4) == (0x996633u | (uint32_t)(0x33 * (way + 1)) << 24));
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(3, tex);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    NO_ERROR();
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR | EGL_OPENGL_BIT, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EXPECT(surface != EGL_NO_SURFACE);

    // ES 3.0 has none of the core capabilities.
    const EGLint es3_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es3_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    glEnable(GL_DEPTH_CLAMP_);
    ERROR_IS(GL_INVALID_ENUM);
    glIsEnabled(GL_CLIP_DISTANCE0_);
    ERROR_IS(GL_INVALID_ENUM);
    glBlendFunc(GL_SRC1_COLOR_, GL_ONE);
    ERROR_IS(GL_INVALID_ENUM);

    EXPECT(eglBindAPI(EGL_OPENGL_API));
    const EGLint core_attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext desktop = eglCreateContext(display, config, EGL_NO_CONTEXT, core_attributes);
    EXPECT(desktop != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, desktop));
    color_maski = (ColorMaski)eglGetProcAddress("glColorMaski");
    enablei = (Enablei)eglGetProcAddress("glEnablei");
    disablei = (Enablei)eglGetProcAddress("glDisablei");
    is_enabledi = (IsEnabledi)eglGetProcAddress("glIsEnabledi");
    get_booleani_v = (GetBooleani_v)eglGetProcAddress("glGetBooleani_v");
    sample_maski = (SampleMaski)eglGetProcAddress("glSampleMaski");
    point_size = (PointSize)eglGetProcAddress("glPointSize");
    point_parameteri = (PointParameteri)eglGetProcAddress("glPointParameteri");
    logic_op = (LogicOp)eglGetProcAddress("glLogicOp");
    EXPECT(color_maski && enablei && disablei && is_enabledi && get_booleani_v && sample_maski && point_size && point_parameteri && logic_op);
    core_phase();

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    puts("gl_core_state: ok");
    return 0;
}
