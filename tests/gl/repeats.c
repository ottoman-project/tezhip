// Draws that repeat the one before them but for one thing: each step changes a uniform, a
// texture's binding or contents, a sampler's unit or object, the vertices' or indices' contents, the indices drawn, the mode, the
// color mask, blending, the program or the framebuffer, picked by a fixed sequence, and draws the next cell of its framebuffer by
// the scissor or by the viewport, sometimes twice. Two programs read uniform blocks, whose ranges, contents, storage and binding
// points change too; with an argument, in desktop OpenGL's 3.3 core, whose textures and samplers have a LOD bias besides. A model of the state says what each cell holds; every pixel is checked.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define SIDE 128
#define CELL 2
#define ROW (SIDE / CELL)
#define CELLS (ROW * ROW)
#define STEPS 7000

static const char *vertex = "layout(location = 0) in vec2 at;\nlayout(location = 1) in vec4 tint;\nout vec4 v;\n"
    "void main() { v = tint; gl_Position = vec4(at, 0.0, 1.0); }\n";
// Red from a texture (the level its LOD bias names), green from a uniform or a block, blue from the vertices, alpha the program's
// or another block's.
#define PROGRAMS 4
static const char *fragments[PROGRAMS] = {
    "uniform sampler2D s;\nuniform vec4 u;\nin vec4 v;\nout vec4 color;\n"
    "void main() { color = vec4(textureLod(s, vec2(0.75, 0.5), 0.0).r, u.x, v.b, 1.0); }\n",
    "uniform sampler2D s;\nuniform vec4 u;\nin vec4 v;\nout vec4 color;\n"
    "void main() { color = vec4(textureLod(s, vec2(0.75, 0.5), 0.0).r, u.x, v.b, 0.2); }\n",
    "uniform sampler2D s;\nlayout(std140) uniform A { vec4 a; };\nin vec4 v;\nout vec4 color;\n"
    "void main() { color = vec4(textureLod(s, vec2(0.75, 0.5), 0.0).r, a.x, v.b, 1.0); }\n",
    "uniform sampler2D s;\nlayout(std140) uniform A { vec4 a; };\nlayout(std140) uniform B { vec4 b; };\nin vec4 v;\nout vec4 color;\n"
    "void main() { color = vec4(textureLod(s, vec2(0.75, 0.5), 0.0).r, a.x, v.b, b.y); }\n",
};
#define STRIDE 256                     // between a uniform buffer's ranges
#define RANGES 4
#define POINTS 3
struct corner { float at[2]; uint8_t tint[4]; };

static uint32_t seed = 12345;
static uint32_t pick(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 16) % n; }

static int desktop;
static GLuint program_of(const char *fragment) {
    const char *head = desktop ? "#version 330 core\n" : "#version 300 es\nprecision highp float;\n";
    const char *texts[2] = {vertex, fragment};
    GLuint program = glCreateProgram();
    for (int k = 0; k < 2; k++) {
        GLuint shader = glCreateShader(k == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        const char *parts[2] = {head, texts[k]};
        glShaderSource(shader, 2, parts, NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    EXPECT(linked);
    return program;
}

#define LOD_BIAS 0x8501

int main(int argc, char **argv) {
    (void)argv;
    desktop = argc > 1;
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    EXPECT(!desktop || eglBindAPI(EGL_OPENGL_API));
    const EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, desktop ? EGL_OPENGL_BIT : EGL_OPENGL_ES3_BIT_KHR, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted, &config, 1, &found) && found == 1);
    const EGLint size[] = {EGL_WIDTH, SIDE, EGL_HEIGHT, SIDE, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, size);
    const EGLint es3[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_NONE};
    const EGLint core[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3,
        EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, desktop ? core : es3);
    EXPECT(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));

    static uint32_t expected[2][CELLS];
    GLuint framebuffers[2] = {0, 0}, image, textures[3], samplers[2], buffers[2], programs[PROGRAMS], uniforms[2], array;
    GLint uniform[PROGRAMS], unit_place[PROGRAMS];
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenTextures(1, &image);
    glBindTexture(GL_TEXTURE_2D, image);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, SIDE, SIDE);
    glGenFramebuffers(1, &framebuffers[1]);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffers[1]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClear(GL_COLOR_BUFFER_BIT);

    // Two texels and a level of one: a LOD bias of 1 reads the level, of red's complement. Sampler objects have a bias of theirs.
    uint8_t red[3];
    int bias[3] = {0, 0, 0}, sampler_bias[2] = {0, 1};
    glGenTextures(3, textures);
    for (int k = 0; k < 3; k++) {
        red[k] = (uint8_t)(40 * k + 10);
        const uint8_t texels[8] = {red[k], 0, 0, 255, red[k], 0, 0, 255}, level[4] = {(uint8_t)~red[k], 0, 0, 255};
        glBindTexture(GL_TEXTURE_2D, textures[k]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
        glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, level);
    }
    glGenSamplers(2, samplers);
    for (int k = 0; k < 2; k++) {
        glSamplerParameteri(samplers[k], GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
        glSamplerParameteri(samplers[k], GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if (desktop) glSamplerParameterf(samplers[k], LOD_BIAS, (float)sampler_bias[k]);
    }
    int held[2] = {-1, -1};      // the sampler object of each unit
    int bound[2] = {0, 1};       // the texture of each unit
    for (int k = 0; k < 2; k++) { glActiveTexture(GL_TEXTURE0 + (GLenum)k); glBindTexture(GL_TEXTURE_2D, textures[bound[k]]); }

    // Two quads (vertices 0-3 and 4-7) of their own blue; indices: each as a list, then the second as a strip, each from an order
    // of its own, so that one drawn as another shows.
    struct corner corners[8];
    uint8_t blue[2] = {30, 90};
    for (int k = 0; k < 8; k++)
        corners[k] = (struct corner){{k & 1 ? 1.0f : -1.0f, k & 2 ? 1.0f : -1.0f}, {0, 0, blue[k / 4], 255}};
    const uint16_t order[16] = {0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7, 4, 5, 6, 7};
    glGenBuffers(2, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof *corners, (void *)0);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof *corners, (void *)8);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof order, order, GL_STATIC_DRAW);

    // Two uniform buffers of RANGES ranges, green in x and alpha in y; the binding points' ranges, the blocks' points.
    static uint8_t data[2][RANGES * STRIDE];
    uint8_t value[2][RANGES][2];
    int range[POINTS][2] = {{0, 0}, {0, 1}, {1, 2}}, point[PROGRAMS][2] = {{0, 0}, {0, 0}, {0, 0}, {0, 1}};
    glGenBuffers(2, uniforms);
#define FILL(b, r) do { for (int c_ = 0; c_ < 2; c_++) { value[b][r][c_] = (uint8_t)pick(256); \
        const float f_ = (float)value[b][r][c_] / 255.0f; memcpy(&data[b][(r) * STRIDE + 4 * c_], &f_, 4); } } while (0)
    for (int b = 0; b < 2; b++) {
        for (int r = 0; r < RANGES; r++) FILL(b, r);
        glBindBuffer(GL_UNIFORM_BUFFER, uniforms[b]);
        glBufferData(GL_UNIFORM_BUFFER, sizeof data[b], data[b], GL_DYNAMIC_DRAW);
    }
    for (int q = 0; q < POINTS; q++) glBindBufferRange(GL_UNIFORM_BUFFER, (GLuint)q, uniforms[range[q][0]], range[q][1] * STRIDE, 16);

    int green[PROGRAMS] = {0}, unit[PROGRAMS] = {0};
    for (int k = 0; k < PROGRAMS; k++) {
        programs[k] = program_of(fragments[k]);
        uniform[k] = glGetUniformLocation(programs[k], "u");
        unit_place[k] = glGetUniformLocation(programs[k], "s");
        for (int b = 0; b < k - 1; b++) glUniformBlockBinding(programs[k], (GLuint)b, (GLuint)point[k][b]);
    }
    int program = 0, target = 0, shape = 0, mask = 15, blend = 0, next[2] = {0, 0};
    glUseProgram(programs[0]);
    glBlendFunc(GL_ZERO, GL_ONE);        // blending keeps what is there
    glViewport(0, 0, SIDE, SIDE);
    int by_viewport = 0;
    for (int step = 0; step < STEPS; step++) {
        switch (pick(22)) {
        case 0: case 1: case 2: green[program] = (int)pick(256); if (program < 2) glUniform4f(uniform[program], (float)green[program] / 255.0f, 0, 0, 0); break;
        case 3: case 4: { int u = (int)pick(2); bound[u] = (int)pick(3); glActiveTexture(GL_TEXTURE0 + (GLenum)u); glBindTexture(GL_TEXTURE_2D, textures[bound[u]]); break; }
        case 5: {
            int u = (int)pick(2);
            red[bound[u]] = (uint8_t)pick(256);
            const uint8_t texels[8] = {red[bound[u]], 0, 0, 255, red[bound[u]], 0, 0, 255};
            glActiveTexture(GL_TEXTURE0 + (GLenum)u);
            const uint8_t level[4] = {(uint8_t)~red[bound[u]], 0, 0, 255};
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE, texels);
            glTexSubImage2D(GL_TEXTURE_2D, 1, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, level);
            break;
        }
        case 6: unit[program] = (int)pick(2); glUniform1i(unit_place[program], unit[program]); break;
        case 7: { int u = (int)pick(2); held[u] = (int)pick(3) - 1; glBindSampler((GLuint)u, held[u] < 0 ? 0 : samplers[held[u]]); break; }
        case 8: {
            int q = (int)pick(2);
            blue[q] = (uint8_t)pick(256);
            for (int k = 4 * q; k < 4 * q + 4; k++) corners[k].tint[2] = blue[q];
            glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(4 * (size_t)q * sizeof *corners), 4 * sizeof *corners, &corners[4 * q]);
            break;
        }
        case 9: case 10: shape = (int)pick(4); break;
        case 11: mask = 8 | (int)pick(8); glColorMask(mask & 1, (mask >> 1) & 1, (mask >> 2) & 1, 1); break;
        case 12: blend = pick(4) == 0; if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND); break;
        case 13: program = (int)pick(PROGRAMS); glUseProgram(programs[program]); break;
        case 14: if (pick(4) == 0) { target = (int)pick(2); glBindFramebuffer(GL_FRAMEBUFFER, framebuffers[target]); } break;
        case 15: case 16: {
            int q = (int)pick(POINTS);
            range[q][0] = (int)pick(2); range[q][1] = (int)pick(RANGES);
            glBindBufferRange(GL_UNIFORM_BUFFER, (GLuint)q, uniforms[range[q][0]], range[q][1] * STRIDE, 16);
            break;
        }
        case 17: {
            int b = (int)pick(2), r = (int)pick(RANGES);
            FILL(b, r);
            glBindBuffer(GL_UNIFORM_BUFFER, uniforms[b]);
            if (pick(2)) glBufferSubData(GL_UNIFORM_BUFFER, r * STRIDE, 16, &data[b][r * STRIDE]);
            else glBufferData(GL_UNIFORM_BUFFER, sizeof data[b], data[b], GL_DYNAMIC_DRAW);
            break;
        }
        case 18: {
            int k = 2 + (int)pick(2), b = (int)pick((uint32_t)(k - 1));
            point[k][b] = (int)pick(POINTS);
            glUniformBlockBinding(programs[k], (GLuint)b, (GLuint)point[k][b]);
            break;
        }
        case 19:
            if (!desktop) break;
            if (pick(2)) { int k = (int)pick(2); sampler_bias[k] = (int)pick(2); glSamplerParameterf(samplers[k], LOD_BIAS, (float)sampler_bias[k]); }
            else { int u = (int)pick(2); bias[bound[u]] = (int)pick(2); glActiveTexture(GL_TEXTURE0 + (GLenum)u); glTexParameterf(GL_TEXTURE_2D, LOD_BIAS, (float)bias[bound[u]]); }
            break;
        default: by_viewport = pick(4) == 0; break;
        }
        const int cell = next[target]++ % CELLS, x = cell % ROW * CELL, y = cell / ROW * CELL;
        if (by_viewport) { glDisable(GL_SCISSOR_TEST); glViewport(x, y, CELL, CELL); }
        else { glEnable(GL_SCISSOR_TEST); glScissor(x, y, CELL, CELL); glViewport(0, 0, SIDE, SIDE); }
        // What is set already, set again.
        if (pick(3) == 0) {
            glColorMask(mask & 1, (mask >> 1) & 1, (mask >> 2) & 1, 1);
            if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
            glBlendFunc(GL_ZERO, GL_ONE);
        }
        for (int again = pick(4) == 0; again >= 0; again--) {
            if (shape == 0) glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, (void *)0);
            else if (shape == 1) glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, (void *)12);
            else if (shape == 2) glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, (void *)24);
            else glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        if (blend) continue;
        const int u = unit[program], *a = range[point[program][0]], *b = range[point[program][1]];
        const int level = desktop && (held[u] < 0 ? bias[bound[u]] : sampler_bias[held[u]]);
        const uint32_t color = (uint8_t)(level ? ~red[bound[u]] : red[bound[u]]) |
            (uint32_t)(program < 2 ? green[program] : value[a[0]][a[1]][0]) << 8 | (uint32_t)blue[shape == 1 || shape == 2] << 16 |
            (uint32_t)(program == 1 ? 51 : program == 3 ? value[b[0]][b[1]][1] : 255) << 24;
        uint32_t written = 0;
        for (int k = 0; k < 4; k++) if (mask >> k & 1) written |= 255u << (8 * k);
        expected[target][cell] = (expected[target][cell] & ~written) | (color & written);
    }
    int wrong = 0;
    for (int k = 0; k < 2; k++) {
        static uint32_t got[SIDE * SIDE];
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffers[k]);
        glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, got);
        for (int i = 0; i < SIDE * SIDE; i++) {
            const uint32_t want = expected[k][i / SIDE / CELL * ROW + i % SIDE / CELL];
            if (got[i] != want && wrong++ < 8) fprintf(stderr, "framebuffer %d, pixel (%d, %d): %08x, expected %08x\n", k, i % SIDE, i / SIDE, got[i], want);
        }
        EXPECT(next[k] > 1000);
    }
    EXPECT(glGetError() == GL_NO_ERROR);
    EXPECT(eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    EXPECT(eglTerminate(display));
    if (wrong) { fprintf(stderr, "%d pixels wrong\n", wrong); return 1; }
    puts("gl_repeats: ok");
    return 0;
}
