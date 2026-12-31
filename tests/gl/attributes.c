// Tezhip's GL ES 2.0 vertex attribute state: each context's arrays and their
// defaults, client pointers and buffer offsets, the buffer an array binds and its deletion, current
// values and their integer reads, and errors.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

static GLint attrib(GLuint index, GLenum pname) {
    GLint value = -12345;
    glGetVertexAttribiv(index, pname, &value);
    return value;
}

int main(void) {
    EGLDisplay display = eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, NULL, EGL_NO_CONTEXT, es2);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context));

    // Defaults.
    for (GLuint k = 0; k < 16; k++) {
        EXPECT(attrib(k, GL_VERTEX_ATTRIB_ARRAY_ENABLED) == 0 && attrib(k, GL_VERTEX_ATTRIB_ARRAY_SIZE) == 4);
        EXPECT(attrib(k, GL_VERTEX_ATTRIB_ARRAY_TYPE) == GL_FLOAT && attrib(k, GL_VERTEX_ATTRIB_ARRAY_STRIDE) == 0);
        EXPECT(attrib(k, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED) == 0 && attrib(k, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING) == 0);
        GLfloat v[4];
        glGetVertexAttribfv(k, GL_CURRENT_VERTEX_ATTRIB, v);
        EXPECT(v[0] == 0 && v[1] == 0 && v[2] == 0 && v[3] == 1);
    }

    // A client array.
    static const uint8_t client[64];
    glVertexAttribPointer(2, 3, GL_UNSIGNED_BYTE, GL_TRUE, 12, client + 4);
    glEnableVertexAttribArray(2);
    EXPECT(attrib(2, GL_VERTEX_ATTRIB_ARRAY_ENABLED) == 1 && attrib(2, GL_VERTEX_ATTRIB_ARRAY_SIZE) == 3);
    EXPECT(attrib(2, GL_VERTEX_ATTRIB_ARRAY_TYPE) == GL_UNSIGNED_BYTE && attrib(2, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED) == 1);
    EXPECT(attrib(2, GL_VERTEX_ATTRIB_ARRAY_STRIDE) == 12 && attrib(2, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING) == 0);
    void *pointer = NULL;
    glGetVertexAttribPointerv(2, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
    EXPECT(pointer == client + 4);
    glDisableVertexAttribArray(2);
    EXPECT(attrib(2, GL_VERTEX_ATTRIB_ARRAY_ENABLED) == 0 && attrib(2, GL_VERTEX_ATTRIB_ARRAY_SIZE) == 3);

    // A buffer's offset: the array keeps the buffer bound when it was given, whatever is bound later.
    GLuint buffers[2];
    glGenBuffers(2, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, 256, NULL, GL_STATIC_DRAW);
    glVertexAttribPointer(5, 2, GL_FIXED, GL_FALSE, 0, (const void *)(uintptr_t)32);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    EXPECT(attrib(5, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING) == (GLint)buffers[0]);
    glGetVertexAttribPointerv(5, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
    EXPECT((uintptr_t)pointer == 32);
    // Deleted: arrays of this context binding it bind none (GL ES 2.0, 2.9).
    glDeleteBuffers(1, &buffers[0]);
    EXPECT(attrib(5, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING) == 0);

    // Current values: missing components are 0 but w; integer reads round.
    glVertexAttrib2f(1, 2.5f, -1.5f);
    GLfloat v[4];
    glGetVertexAttribfv(1, GL_CURRENT_VERTEX_ATTRIB, v);
    EXPECT(v[0] == 2.5f && v[1] == -1.5f && v[2] == 0 && v[3] == 1);
    GLint i[4];
    glGetVertexAttribiv(1, GL_CURRENT_VERTEX_ATTRIB, i);
    EXPECT(i[0] == 3 && i[1] == -2 && i[2] == 0 && i[3] == 1);
    const GLfloat four[4] = {4, 3, 2, 0.5f};
    glVertexAttrib4fv(15, four);
    glGetVertexAttribfv(15, GL_CURRENT_VERTEX_ATTRIB, v);
    EXPECT(v[0] == 4 && v[3] == 0.5f);
    glVertexAttrib1f(15, 9);
    glGetVertexAttribfv(15, GL_CURRENT_VERTEX_ATTRIB, v);
    EXPECT(v[0] == 9 && v[1] == 0 && v[2] == 0 && v[3] == 1);
    EXPECT(glGetError() == GL_NO_ERROR);

    glVertexAttribPointer(16, 4, GL_FLOAT, GL_FALSE, 0, NULL);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glVertexAttribPointer(0, 5, GL_FLOAT, GL_FALSE, 0, NULL);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glVertexAttribPointer(0, 4, GL_INT, GL_FALSE, 0, NULL);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, -4, NULL);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glEnableVertexAttribArray(16);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glVertexAttrib1f(16, 0);
    EXPECT(glGetError() == GL_INVALID_VALUE);
    glGetVertexAttribiv(0, 0x1234, i);
    EXPECT(glGetError() == GL_INVALID_ENUM);
    glGetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_SIZE, &pointer);
    EXPECT(glGetError() == GL_INVALID_ENUM);

    // Each context has its own arrays.
    EGLContext other = eglCreateContext(display, NULL, context, es2);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, other));
    EXPECT(attrib(2, GL_VERTEX_ATTRIB_ARRAY_SIZE) == 4);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, other) && eglDestroyContext(display, context) && eglTerminate(display));
    printf("gl attributes: ok\n");
    return 0;
}
