// A program that ends without closing its display, right after a swap, as many do: the target's own thread may still be submitting and
// presenting the last frames, and the process has to end as if it were not. Run as this program again with
// an argument, several times, for how far that thread is differs.
#define EGL_EGLEXT_PROTOTYPES
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <spawn.h>
#include <sys/wait.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define RUNS 16
#define FRAMES 12
#define DRAWS 3000

void *layer_metal(double width, double height);
extern char **environ;

static GLuint shader(GLenum kind, const char *text) {
    GLuint made = glCreateShader(kind);
    glShaderSource(made, 1, &text, NULL);
    glCompileShader(made);
    return made;
}

static int leave_open(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_NONE};
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &count) && count == 1);
    EGLSurface surface = eglCreateWindowSurface(display, config, (EGLNativeWindowType)layer_metal(64, 64), NULL);
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(eglMakeCurrent(display, surface, surface, context));
    GLuint program = glCreateProgram();
    glAttachShader(program, shader(GL_VERTEX_SHADER, "attribute vec2 at; uniform vec4 by; void main() { gl_Position = vec4(at + by.xy, 0.0, 1.0); }"));
    glAttachShader(program, shader(GL_FRAGMENT_SHADER, "void main() { gl_FragColor = vec4(1.0); }"));
    glLinkProgram(program);
    glUseProgram(program);
    static const float corners[] = {0, 0, 0.1f, 0, 0, 0.1f};
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, corners);
    glEnableVertexAttribArray(0);
    GLint by = glGetUniformLocation(program, "by");
    for (int frame = 0; frame < FRAMES; frame++) {
        for (int k = 0; k < DRAWS; k++) {
            glUniform4f(by, (float)(k % 20) / 20, (float)frame / FRAMES, 0, 0);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        EXPECT(eglSwapBuffers(display, surface));
    }
    EXPECT(glGetError() == GL_NO_ERROR);
    return 0;
}

int main(int count, char **arguments) {
    if (count > 1) return leave_open();
    for (int run = 0; run < RUNS; run++) {
        char *again[] = {arguments[0], "again", NULL};
        pid_t child;
        int status = 0;
        EXPECT(posix_spawn(&child, arguments[0], NULL, NULL, again, environ) == 0);
        EXPECT(waitpid(child, &status, 0) == child);
        if (status != 0) fprintf(stderr, "run %d: status %x\n", run, (unsigned)status);
        EXPECT(status == 0);
    }
    printf("gl exit: ok\n");
    return 0;
}
