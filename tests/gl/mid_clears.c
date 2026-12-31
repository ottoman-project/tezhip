// Clears in the middle of drawing: of depth, stencil or color alone, which go on inside the open pass, whole and scissored,
// into a pbuffer and a framebuffer object. Random orders of them and of draws testing depth and stencil, beside the same on the CPU
// (tests/scene/model.h).
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdlib.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include "../scene/model.h"
#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static GLuint shader(GLenum kind, const char *text) {
    GLuint s = glCreateShader(kind);
    glShaderSource(s, 1, &text, NULL);
    glCompileShader(s);
    return s;
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_ES_API));
    const EGLint wants[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                            EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wants, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, SIDE, EGL_HEIGHT, SIDE, EGL_NONE}, es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    GLuint program = glCreateProgram();
    glAttachShader(program, shader(GL_VERTEX_SHADER, "attribute vec2 p; uniform float z; void main() { gl_Position = vec4(p, z, 1.0); }"));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, "precision mediump float; uniform vec4 c; void main() { gl_FragColor = c; }"));
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    glUseProgram(program);
    const GLint at_z = glGetUniformLocation(program, "z"), at_c = glGetUniformLocation(program, "c"), at_p = glGetAttribLocation(program, "p");
    static const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    GLuint vertices;
    glGenBuffers(1, &vertices);
    glBindBuffer(GL_ARRAY_BUFFER, vertices);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glEnableVertexAttribArray((GLuint)at_p);
    glVertexAttribPointer((GLuint)at_p, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    GLuint framebuffer, texture, depth;
    glGenFramebuffers(1, &framebuffer);
    glGenTextures(1, &texture);
    glGenRenderbuffers(1, &depth);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SIDE, SIDE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES, SIDE, SIDE);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && glGetError() == GL_NO_ERROR);

    static Model m;
    for (int round = 0; round < 60; round++) {
        glBindFramebuffer(GL_FRAMEBUFFER, round % 2 ? framebuffer : 0);
        // The last steps show the stencil's values.
        for (int step = 0; step < 35; step++) {
            const int first = step == 0, shows = step >= 32, draws = shows || (!first && pick(2));
            const Area cut = pick_area();
            const int scissors = !first && !shows && pick(3) == 0;
            const Area within = scissors ? cut : whole_area;
            if (scissors) glEnable(GL_SCISSOR_TEST);
            else glDisable(GL_SCISSOR_TEST);
            glScissor(cut.x0, cut.y0, cut.x1 - cut.x0, cut.y1 - cut.y0);
            const uint32_t color = pick_color();
            const float r = (color & 1), g = (color >> 8 & 1), b = (color >> 16 & 1), a = (color >> 24 & 1), z = shows ? 0 : pick_depth();
            if (draws) {
                // A viewport of its own, which clears do not go by.
                const Area view = shows || pick(3) ? whole_area : pick_area();
                glViewport(view.x0, view.y0, view.x1 - view.x0, view.y1 - view.y0);
                const Tests t = {shows ? 0 : (int)pick(2), shows ? 2 : (int)pick(3), shows ? (unsigned)(step - 32) : pick(3)};
                if (t.depth) glEnable(GL_DEPTH_TEST);
                else glDisable(GL_DEPTH_TEST);
                if (t.stencil) glEnable(GL_STENCIL_TEST);
                else glDisable(GL_STENCIL_TEST);
                glStencilFunc(t.stencil == 1 ? GL_ALWAYS : GL_EQUAL, (GLint)t.reference, 0xff);
                glStencilOp(GL_KEEP, GL_KEEP, t.stencil == 1 ? GL_REPLACE : GL_KEEP);
                glUniform1f(at_z, z * 2 - 1);
                glUniform4f(at_c, r, g, b, a);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                static const int layers[SLOTS] = {0, -1};
                const uint32_t colors[SLOTS] = {color, 0};
                model_draw(&m, layers, 0, meet(within, view), t, z, colors);
            } else {
                const unsigned what = first ? 7 : 1 + pick(7), stencil = pick(3);
                glClearColor(r, g, b, a);
                glClearDepthf(z);
                glClearStencil((GLint)stencil);
                glClear((what & 1 ? GL_COLOR_BUFFER_BIT : 0) | (what & 2 ? GL_DEPTH_BUFFER_BIT : 0) | (what & 4 ? GL_STENCIL_BUFFER_BIT : 0));
                if (what & 1) model_clear_color(&m, 0, 0, within, color);
                model_clear_depth(&m, 0, within, what >> 1, z, stencil);
            }
        }
        uint32_t pixels[PIXELS];
        glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        EXPECT(glGetError() == GL_NO_ERROR);
        char what[32];
        snprintf(what, sizeof what, "round %d", round);
        if (!same_colors(what, &m, 0, 0, pixels, SIDE * 4, ~0u)) return 1;
    }
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) && eglTerminate(display));
    printf("gl clears between draws: ok\n");
    return 0;
}
