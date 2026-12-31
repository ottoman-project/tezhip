// Tezhip's GL ES 2.0 vertex arrays the targets do not fetch as they are, converted to
// floats: integers read as floats (positions of GL_SHORT, GL_BYTE, colors of GL_UNSIGNED_BYTE), GL_FIXED,
// 3-component normalized bytes and shorts at strides of 3 and 6, an offset of 2 bytes, from client memory and
// from buffers, with glDrawArrays and glDrawElements, and a buffer rewritten after its conversion. Every pixel
// checked; values exact.
#define EGL_EGLEXT_PROTOTYPES 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define W 4
#define H 4

static uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a) { return r | (g << 8) | (b << 16) | (a << 24); }

// Draws the strip of four and checks that the left half (`half` 1), the right half (2) or all (0) is `color`, the
// rest black.
#define check(color, half) check_at(__LINE__, color, half)
static void check_at(int line, uint32_t color, int half) {
    uint32_t got[W * H];
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) { fprintf(stderr, "line %d: GL error 0x%x\n", line, error); exit(1); }
    for (int i = 0; i < W * H; i++) {
        int x = i % W;
        int inside = half == 0 || (half == 1 && x < W / 2) || (half == 2 && x >= W / 2) || (half == 3 && x >= 1);
        uint32_t want = inside ? color : rgba(0, 0, 0, 255);
        if (got[i] != want) {
            fprintf(stderr, "line %d: pixel (%d, %d): %08x, expected %08x\n", line, x, i / W, got[i], want);
            exit(1);
        }
    }
}

static void clear(void) { glClear(GL_COLOR_BUFFER_BIT); }

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    const EGLint any[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    EXPECT(eglChooseConfig(display, any, &config, 1, &count) && count == 1);
    const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    const EGLint es2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, es2);
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    const char *vs_text = "attribute vec4 p;\nattribute vec4 color;\nvarying vec4 v;\nvoid main() { v = color; gl_Position = p; }\n";
    const char *fs_text = "precision mediump float;\nvarying vec4 v;\nvoid main() { gl_FragColor = v; }\n";
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &vs_text, NULL);
    glShaderSource(fs, 1, &fs_text, NULL);
    glCompileShader(vs);
    glCompileShader(fs);
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "p");
    glBindAttribLocation(program, 1, "color");
    glLinkProgram(program);
    glUseProgram(program);
    glClearColor(0, 0, 0, 1);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);

    // Client memory: positions as shorts read as floats, colors as 3-component normalized bytes at a stride of 3.
    const int16_t shorts[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    const uint8_t rgb[12] = {10, 20, 30, 10, 20, 30, 10, 20, 30, 10, 20, 30};
    glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, 0, shorts);
    glVertexAttribPointer(1, 3, GL_UNSIGNED_BYTE, GL_TRUE, 0, rgb);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    check(rgba(10, 20, 30, 255), 0);
    // The same through client indices.
    const uint8_t indices[4] = {0, 1, 2, 3};
    clear();
    glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_BYTE, indices);
    check(rgba(10, 20, 30, 255), 0);

    // Buffers: positions as bytes read as floats, colors as bytes read as floats (1 and 0).
    GLuint buffers[4];
    glGenBuffers(4, buffers);
    const int8_t bytes[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof bytes, bytes, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_BYTE, GL_FALSE, 0, NULL);
    const uint8_t ones[16] = {1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1};
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof ones, ones, GL_STATIC_DRAW);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_FALSE, 0, NULL);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    check(rgba(255, 0, 255, 255), 0);

    // GL_FIXED positions (1.0 is 65536) from x -0.5: columns 1 to 3; colors as 3-component normalized shorts at a
    // stride of 6.
    const int32_t fixed[8] = {-32768, -65536, 65536, -65536, -32768, 65536, 65536, 65536};
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof fixed, fixed, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FIXED, GL_FALSE, 0, NULL);
    const uint16_t wide[12] = {257 * 40, 257 * 50, 257 * 60, 257 * 40, 257 * 50, 257 * 60, 257 * 40, 257 * 50, 257 * 60, 257 * 40, 257 * 50, 257 * 60};
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof wide, wide, GL_STATIC_DRAW);
    glVertexAttribPointer(1, 3, GL_UNSIGNED_SHORT, GL_TRUE, 0, NULL);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    check(rgba(40, 50, 60, 255), 3);

    // Float positions at an offset of 2 bytes (components off their size's multiples: converted), from buffer indices.
    uint8_t packed[2 + 32];
    const float corners[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
    memset(packed, 0, sizeof packed);
    memcpy(packed + 2, corners, sizeof corners);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[2]);
    glBufferData(GL_ARRAY_BUFFER, sizeof packed, packed, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (const void *)(uintptr_t)2);
    const uint16_t list[4] = {0, 1, 2, 3};
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[3]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof list, list, GL_STATIC_DRAW);
    clear();
    glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, NULL);
    check(rgba(40, 50, 60, 255), 0);

    // A converted buffer rewritten: the next draw converts it again (shorts covering the left half, then the right).
    const int16_t left[8] = {-1, -1, 0, -1, -1, 1, 0, 1};
    const int16_t right[8] = {0, -1, 1, -1, 0, 1, 1, 1};
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof left, left, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, 0, NULL);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    check(rgba(40, 50, 60, 255), 1);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof right, right);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    check(rgba(40, 50, 60, 255), 2);

    // A format the targets fetch (2-component normalized bytes) at a stride of 3: fetched as it is.
    const uint8_t pairs[12] = {70, 80, 0, 70, 80, 0, 70, 80, 0, 70, 80, 0};
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof pairs, pairs, GL_STATIC_DRAW);
    glVertexAttribPointer(1, 2, GL_UNSIGNED_BYTE, GL_TRUE, 3, NULL);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof shorts, shorts, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, 0, NULL);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    check(rgba(70, 80, 0, 255), 0);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ARRAY_BUFFER, sizeof wide, wide, GL_STATIC_DRAW);
    glVertexAttribPointer(1, 3, GL_UNSIGNED_SHORT, GL_TRUE, 0, NULL);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);

    // Normalized shorts at their ends (32767 and -32768 are 1 and -1 under either rule).
    const int16_t ends[8] = {-32768, -32768, 32767, -32768, -32768, 32767, 32767, 32767};
    glBufferData(GL_ARRAY_BUFFER, sizeof ends, ends, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_SHORT, GL_TRUE, 0, NULL);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    check(rgba(40, 50, 60, 255), 0);

    // Normalized unsigned byte pairs at a buffer offset of 1, packed (stride 2): a strip over everything, then a
    // fan from vertex 4 over the right half (dEQP-GLES2's draw.random.14). Both targets read such an array wrongly
    // unconverted (at strides 2 and 4; offset 2 reads correctly). Then a buffer at offset 0, stride 3, that a
    // client array in the same draw rebases (from vertex 1) to byte 3: converted too, its vertices from the
    // rebased start (unconverted, this one happens to read correctly).
    const char *bytes_vs = "attribute vec2 q;\nvoid main() { gl_Position = vec4(q * 2.0 - 1.0, 0.0, 1.0); }\n";
    const char *white_fs = "precision mediump float;\nvoid main() { gl_FragColor = vec4(1.0); }\n";
    GLuint bvs = glCreateShader(GL_VERTEX_SHADER), bfs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(bvs, 1, &bytes_vs, NULL);
    glShaderSource(bfs, 1, &white_fs, NULL);
    glCompileShader(bvs);
    glCompileShader(bfs);
    GLuint bytes_program = glCreateProgram();
    glAttachShader(bytes_program, bvs);
    glAttachShader(bytes_program, bfs);
    glBindAttribLocation(bytes_program, 0, "q");
    glLinkProgram(bytes_program);
    glUseProgram(bytes_program);
    glDisableVertexAttribArray(1);
    const uint8_t odd[1 + 16] = {77, 0, 0, 255, 0, 0, 255, 255, 255, 128, 0, 255, 0, 255, 255, 128, 255};
    glBindBuffer(GL_ARRAY_BUFFER, buffers[2]);
    glBufferData(GL_ARRAY_BUFFER, sizeof odd, odd, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_UNSIGNED_BYTE, GL_TRUE, 0, (const void *)(uintptr_t)1);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    check(rgba(255, 255, 255, 255), 0);
    clear();
    glDrawArrays(GL_TRIANGLE_FAN, 4, 4);
    check(rgba(255, 255, 255, 255), 2);
    // The buffer at offset 0, rebased by a client array's draw from vertex 1: bound at byte 3.
    const char *rebased_vs = "attribute vec2 q;\nattribute vec4 k;\nvarying vec4 v;\n"
        "void main() { v = k; gl_Position = vec4(q * 2.0 - 1.0, 0.0, 1.0); }\n";
    const char *varying_fs = "precision mediump float;\nvarying vec4 v;\nvoid main() { gl_FragColor = v; }\n";
    GLuint rvs = glCreateShader(GL_VERTEX_SHADER), rfs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(rvs, 1, &rebased_vs, NULL);
    glShaderSource(rfs, 1, &varying_fs, NULL);
    glCompileShader(rvs);
    glCompileShader(rfs);
    GLuint rebased_program = glCreateProgram();
    glAttachShader(rebased_program, rvs);
    glAttachShader(rebased_program, rfs);
    glBindAttribLocation(rebased_program, 0, "q");
    glBindAttribLocation(rebased_program, 1, "k");
    glLinkProgram(rebased_program);
    glUseProgram(rebased_program);
    const uint8_t aligned[15] = {9, 9, 0, 0, 0, 0, 255, 0, 0, 0, 255, 0, 255, 255, 0};
    glBufferData(GL_ARRAY_BUFFER, sizeof aligned, aligned, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_UNSIGNED_BYTE, GL_TRUE, 3, NULL);
    const float tints[5 * 4] = {0, 0, 0, 0, 0.2f, 0.4f, 0.6f, 1, 0.2f, 0.4f, 0.6f, 1, 0.2f, 0.4f, 0.6f, 1, 0.2f, 0.4f, 0.6f, 1};
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, tints);
    glEnableVertexAttribArray(1);
    clear();
    glDrawArrays(GL_TRIANGLE_STRIP, 1, 4);
    check(rgba(51, 102, 153, 255), 0);
    glDisableVertexAttribArray(1);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[2]);

    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglDestroyContext(display, context) && eglDestroySurface(display, surface) && eglTerminate(display));
    printf("gl formats: ok\n");
    return 0;
}
