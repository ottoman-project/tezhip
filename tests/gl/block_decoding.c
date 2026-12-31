// Not in the build: compares two GPUs' ETC2, EAC and ASTC decoding.
//   block_decoding FILE        draws 2,304 random blocks (ASTC's void extents among them) of each of the 38 formats, texel for texel, as floats, into FILE
//   block_decoding -c A B      compares two such files, naming the farthest texel of a format where any is more than 1/255 apart
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>
#include <GLES3/gl31.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const int S[14][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};
#define N 48
static uint64_t seed = 88172645463325252ull;
static uint32_t rnd(void) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (uint32_t)(seed >> 16);
}
static GLuint prog(void) {
    const char *t[2] = {
        "#version 300 es\nvoid main(){gl_Position=vec4(gl_VertexID==1?3.:-1.,gl_VertexID==2?3.:-1.,0,1);}",
        "#version 300 es\nprecision highp float;uniform highp sampler2D t;out vec4 o;void main(){o=texelFetch(t,ivec2(gl_FragCoord.xy),0);}"};
    GLuint p = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint s = glCreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(s, 1, &t[k], 0);
        glCompileShader(s);
        glAttachShader(p, s);
    }
    glLinkProgram(p);
    return p;
}
static void size(int f, int *w, int *h) {
    *w = f < 10 ? 4 : S[(f - 10) % 14][0];
    *h = f < 10 ? 4 : S[(f - 10) % 14][1];
}
int main(int c, char **v) {
    static float a[N * 12 * N * 12 * 4], b[N * 12 * N * 12 * 4];
    if (c == 4) {
        FILE *x = fopen(v[2], "rb"), *y = fopen(v[3], "rb");
        for (int f = 0; f < 38; f++) {
            int w, h;
            size(f, &w, &h);
            size_t n = (size_t)N * w * N * h * 4;
            fread(a, 4, n, x);
            fread(b, 4, n, y);
            double m = 0;
            long over = 0, at = -1;
            for (size_t k = 0; k < n; k++) {
                double d = fabs(a[k] - b[k]);
                if (d > m) {
                    m = d;
                    at = k;
                }
                if (!(d <= 1.01 / 255)) over++;
            }
            printf("%2d %2dx%-2d max %.5f over %ld", f, w, h, m, over);
            if (over) {
                long p = at / 4;
                long px = p % (N * w), py = p / (N * w);
                printf(" texel (%ld,%ld) block (%ld,%ld): %f %f %f %f / %f %f %f %f", px, py, px / w, py / h, a[p * 4], a[p * 4 + 1], a[p * 4 + 2],
                       a[p * 4 + 3], b[p * 4], b[p * 4 + 1], b[p * 4 + 2], b[p * 4 + 3]);
            }
            puts("");
        }
        return 0;
    }
    EGLDisplay d = eglGetDisplay(0);
    eglInitialize(d, 0, 0);
    EGLint ca[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_NONE}, n;
    EGLConfig g;
    eglChooseConfig(d, ca, &g, 1, &n);
    EGLint pa[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE}, xa[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLSurface s = eglCreatePbufferSurface(d, g, pa);
    EGLContext x = eglCreateContext(d, g, 0, xa);
    if (!eglMakeCurrent(d, s, s, x)) {
        puts("no context");
        return 1;
    }
    printf("%s\n", glGetString(GL_RENDERER));
    GLuint va;
    glGenVertexArrays(1, &va);
    glBindVertexArray(va);
    glUseProgram(prog());
    FILE *o = fopen(v[1], "wb");
    static const GLenum E[10] = {GL_COMPRESSED_RGB8_ETC2,
                                 GL_COMPRESSED_SRGB8_ETC2,
                                 GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2,
                                 GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2,
                                 GL_COMPRESSED_RGBA8_ETC2_EAC,
                                 GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC,
                                 GL_COMPRESSED_R11_EAC,
                                 GL_COMPRESSED_SIGNED_R11_EAC,
                                 GL_COMPRESSED_RG11_EAC,
                                 GL_COMPRESSED_SIGNED_RG11_EAC};
    for (int f = 0; f < 38; f++) {
        int w, h;
        size(f, &w, &h);
        int wd = N * w, hg = N * h;
        static uint32_t bl[N * N * 4];
        for (int k = 0; k < N * N * 4; k++) bl[k] = rnd();
        if (f >= 10)
            for (int k = 0; k < N * N; k += 7) {
                bl[4 * k] = (bl[4 * k] & ~0x1ffu) | 0x1fc;
                if (k % 2) bl[4 * k] &= ~0x200u;
                if (k % 3) {
                    bl[4 * k] |= 0xfffffc00u;
                    bl[4 * k + 1] = ~0u;
                }
            }
        GLenum fm = f < 10 ? E[f] : f < 24 ? 0x93B0 + f - 10 : 0x93D0 + f - 24;
        int by = f < 10 ? (f < 4 || f == 6 || f == 7 ? 8 : 16) : 16;
        GLuint t, r, fb;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glCompressedTexImage2D(GL_TEXTURE_2D, 0, fm, wd, hg, 0, N * N * by, bl);
        glGenRenderbuffers(1, &r);
        glBindRenderbuffer(GL_RENDERBUFFER, r);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, wd, hg);
        glGenFramebuffers(1, &fb);
        glBindFramebuffer(GL_FRAMEBUFFER, fb);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, r);
        glViewport(0, 0, wd, hg);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(0, 0, wd, hg, GL_RGBA, GL_FLOAT, a);
        GLenum e = glGetError();
        if (e) printf("format %d error %x\n", f, e);
        fwrite(a, 4, (size_t)wd * hg * 4, o);
        glDeleteTextures(1, &t);
        glDeleteFramebuffers(1, &fb);
        glDeleteRenderbuffers(1, &r);
    }
    fclose(o);
    return 0;
}
