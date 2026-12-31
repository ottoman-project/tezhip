// Tezhip's cube map arrays (GL_EXT_texture_cube_map_array) and multisample arrays (GL_OES_texture_storage_multisample_2d_array)
// in an ES 3.1 context, every value checked against one computed here: each texel of each level, face and
// cube sampled, gathered, compared, loaded and stored; mipmaps, attached layers, copies, atomics, textures without texels,
// sizes, level queries, state and errors.
#include <stdint.h>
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


static GLuint program_of(int count, const GLenum *stages, const char **texts) {
    GLuint program = glCreateProgram();
    for (int k = 0; k < count; k++) {
        GLuint shader = glCreateShader(stages[k]);
        NO_ERROR();
        glShaderSource(shader, 1, &texts[k], NULL);
        glCompileShader(shader);
        glAttachShader(program, shader);
        GLint type = 0;
        glGetShaderiv(shader, GL_SHADER_TYPE, &type);
        EXPECT(type == (GLint)stages[k]);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof log, NULL, log);
        fprintf(stderr, "link failed:\n%s\n", log);
        exit(1);
    }
    NO_ERROR();
    return program;
}

// ES 3.1's commands and the extensions', found as an application finds them.
static PFNGLDISPATCHCOMPUTEPROC dispatch;
static PFNGLMEMORYBARRIERPROC barrier;
static PFNGLBINDIMAGETEXTUREPROC bind_image;
static PFNGLGETTEXLEVELPARAMETERIVPROC level_parameter;
static PFNGLTEXSTORAGE3DMULTISAMPLEOESPROC storage_multisample;
static PFNGLCOPYIMAGESUBDATAEXTPROC copy_image;

static GLuint compute_of(const char *text) {
    GLenum stage = GL_COMPUTE_SHADER;
    return program_of(1, &stage, &text);
}

#define HEAD "#version 310 es\n#extension GL_EXT_texture_cube_map_array : require\nprecision highp float;\nprecision highp int;\n" \
    "precision highp samplerCubeArray;\nprecision highp isamplerCubeArray;\nprecision highp usamplerCubeArray;\n" \
    "precision highp samplerCubeArrayShadow;\nprecision highp uimageCubeArray;\nprecision highp uimage2D;\n" \
    "layout(std430, binding = 0) buffer R { uint r[]; };\n" \
    "layout(local_size_x = 1) in;\n"
// The direction to texel `p` of face `f` of a level `n` wide.
#define TOWARD "vec3 toward(ivec2 p, int f, int n) {\n" \
    "    float s = (2.0 * float(p.x) + 1.0) / float(n) - 1.0, t = (2.0 * float(p.y) + 1.0) / float(n) - 1.0;\n" \
    "    if (f == 0) return vec3(1.0, -t, -s);\n    if (f == 1) return vec3(-1.0, -t, s);\n    if (f == 2) return vec3(s, 1.0, t);\n" \
    "    if (f == 3) return vec3(s, -1.0, -t);\n    if (f == 4) return vec3(s, -t, 1.0);\n    return vec3(-s, -t, -1.0);\n}\n"

enum { SIDE = 8, CUBES = 3, LAYERS = 6 * CUBES, LEVELS = 4, TEXELS = SIDE * SIDE * LAYERS };
static GLuint results;

static uint32_t value_of(int x, int y, int layer, int level) {
    return 0x10000u + (uint32_t)(x + 16 * y + 256 * layer + 8192 * level);
}

static const uint32_t *run(GLuint program, int x, int y, int z) {
    glUseProgram(program);
    dispatch((GLuint)x, (GLuint)y, (GLuint)z);
    barrier(GL_ALL_BARRIER_BITS);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    const uint32_t *r = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 16 * TEXELS, GL_MAP_READ_BIT);
    EXPECT(r != NULL);
    NO_ERROR();
    return r;
}

static void done(void) { glUnmapBuffer(GL_SHADER_STORAGE_BUFFER); }

static void nearest(GLenum target) {
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

static GLuint sampler_program(void) {
    return compute_of(HEAD "layout(binding = 0) uniform usamplerCubeArray s;\nuniform int level;\n" TOWARD
        "void main() {\n    ivec3 p = ivec3(gl_WorkGroupID), n = textureSize(s, level);\n"
        "    r[p.x + n.x * (p.y + n.x * p.z)] = textureLod(s, vec4(toward(p.xy, p.z % 6, n.x), float(p.z / 6)), float(level)).x + uint(n.z) * 0x1000000u;\n}\n");
}

// Every texel of each level, uploaded whole (`storage` false) or into immutable storage by layers.
static GLuint texels(GLuint program, int storage, int levels) {
    GLuint texture;
    glGenTextures(1, &texture);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, texture);
    nearest(GL_TEXTURE_CUBE_MAP_ARRAY_EXT);
    static uint32_t from[TEXELS];
    if (storage) glTexStorage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, levels, GL_R32UI, SIDE, SIDE, LAYERS);
    for (int level = 0; level < levels; level++) {
        const int n = SIDE >> level;
        for (int k = 0; k < n * n * LAYERS; k++) from[k] = value_of(k % n, k / n % n, k / n / n, level);
        if (!storage) { glTexImage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, level, GL_R32UI, n, n, LAYERS, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, from); continue; }
        // From a layer that is no cube's first.
        glTexSubImage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, level, 0, 0, 0, n, n, 4, GL_RED_INTEGER, GL_UNSIGNED_INT, from);
        glTexSubImage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, level, 0, 0, 4, n, n, LAYERS - 4, GL_RED_INTEGER, GL_UNSIGNED_INT, from + 4 * n * n);
    }
    NO_ERROR();
    glUseProgram(program);
    for (int level = 0; level < levels; level++) {
        const int n = SIDE >> level;
        glUniform1i(glGetUniformLocation(program, "level"), level);
        const uint32_t *r = run(program, n, n, LAYERS);
        for (int k = 0; k < n * n * LAYERS; k++) EXPECT(r[k] == value_of(k % n, k / n % n, k / n / n, level) + CUBES * 0x1000000u);
        done();
        GLint width = 0, depth = 0;
        level_parameter(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, level, GL_TEXTURE_WIDTH, &width);
        level_parameter(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, level, GL_TEXTURE_DEPTH, &depth);
        EXPECT(width == n && depth == LAYERS);
    }
    return texture;
}

// Images of a whole level and of one layer: loads, stores, sizes and atomics, read back by the sampler.
static void images(GLuint sampling, GLuint texture, int levels) {
    GLuint whole = compute_of("#version 310 es\n#extension GL_EXT_texture_cube_map_array : require\n#extension GL_OES_shader_image_atomic : require\n"
        "precision highp float;\nprecision highp int;\nprecision highp uimageCubeArray;\nlayout(local_size_x = 1) in;\n"
        "layout(std430, binding = 0) buffer R { uint r[]; };\nlayout(r32ui, binding = 1) uniform uimageCubeArray i;\n"
        "void main() {\n    ivec3 p = ivec3(gl_WorkGroupID), n = imageSize(i);\n    int at = p.x + n.x * (p.y + n.y * p.z);\n"
        "    r[at] = imageLoad(i, p).x + uint(n.z) * 0x1000000u;\n"
        "    if (p.x % 2 == 0) imageAtomicAdd(i, p, 0x100000u);\n    else imageStore(i, p, uvec4(uint(at), 0u, 0u, 0u));\n}\n");
    GLuint one = compute_of(HEAD "layout(r32ui, binding = 1) uniform uimage2D i;\n"
        "void main() { ivec2 p = ivec2(gl_WorkGroupID); r[p.x + imageSize(i).x * p.y] = imageLoad(i, p).x; }\n");
    for (int level = 0; level < levels; level++) {
        const int n = SIDE >> level;
        bind_image(1, texture, level, GL_TRUE, 0, GL_READ_WRITE, GL_R32UI);
        const uint32_t *r = run(whole, n, n, LAYERS);
        for (int k = 0; k < n * n * LAYERS; k++) EXPECT(r[k] == value_of(k % n, k / n % n, k / n / n, level) + CUBES * 0x1000000u);
        done();
        glUseProgram(sampling);
        glUniform1i(glGetUniformLocation(sampling, "level"), level);
        r = run(sampling, n, n, LAYERS);
        for (int k = 0; k < n * n * LAYERS; k++) {
            const uint32_t wanted = k % n % 2 == 0 ? value_of(k % n, k / n % n, k / n / n, level) + 0x100000u : (uint32_t)k;
            EXPECT(r[k] == wanted + CUBES * 0x1000000u);
        }
        done();
        for (int layer = 1; layer < LAYERS; layer += 5) {
            bind_image(1, texture, level, GL_FALSE, layer, GL_READ_ONLY, GL_R32UI);
            r = run(one, n, n, 1);
            for (int k = 0; k < n * n; k++) {
                const uint32_t wanted = k % n % 2 == 0 ? value_of(k % n, k / n, layer, level) + 0x100000u : (uint32_t)(k + n * n * layer);
                EXPECT(r[k] == wanted);
            }
            done();
        }
    }
    glDeleteProgram(whole);
    glDeleteProgram(one);
}

// Comparisons and gathers of depths and colors, each layer its own.
static void comparisons(void) {
    GLuint textures[2];
    glGenTextures(2, textures);
    static float depths[TEXELS];
    static uint8_t colors[TEXELS][4];
    for (int k = 0; k < TEXELS; k++) {
        depths[k] = (float)(k / (SIDE * SIDE) + 1) / 32.0f;
        for (int c = 0; c < 4; c++) colors[k][c] = (uint8_t)(k / (SIDE * SIDE) * 4 + c);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, textures[0]);
    glTexImage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, 0, GL_DEPTH_COMPONENT32F, SIDE, SIDE, LAYERS, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, textures[1]);
    glTexImage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, 0, GL_RGBA8, SIDE, SIDE, LAYERS, 0, GL_RGBA, GL_UNSIGNED_BYTE, colors);
    nearest(GL_TEXTURE_CUBE_MAP_ARRAY_EXT);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP_ARRAY_EXT);
    NO_ERROR();
    GLuint program = compute_of("#version 310 es\n#extension GL_OES_texture_cube_map_array : require\n#extension GL_EXT_gpu_shader5 : enable\n"
        "precision highp float;\nprecision highp int;\nprecision highp samplerCubeArray;\nprecision highp samplerCubeArrayShadow;\n"
        "layout(local_size_x = 1) in;\nlayout(std430, binding = 0) buffer R { uint r[]; };\n"
        "layout(binding = 0) uniform samplerCubeArrayShadow s;\nlayout(binding = 1) uniform samplerCubeArray c;\n" TOWARD
        "void main() {\n    int layer = int(gl_WorkGroupID.x);\n    vec4 at = vec4(toward(ivec2(3, 4), layer % 6, 8), float(layer / 6));\n"
        "    float own = float(layer + 1) / 32.0;\n    uint bits = 0u;\n"
        "    if (texture(s, at, own - 0.01) == 1.0) bits |= 1u;\n    if (texture(s, at, own + 0.01) == 0.0) bits |= 2u;\n"
        "    if (textureGather(s, at, own - 0.01) == vec4(1.0)) bits |= 4u;\n    if (textureGather(s, at, own + 0.01) == vec4(0.0)) bits |= 8u;\n"
        "    vec4 color = vec4(ivec4(0, 1, 2, 3) + 4 * layer) / 255.0;\n"
        "    if (all(lessThan(abs(textureGather(c, at, 2) - color.zzzz), vec4(0.001)))) bits |= 16u;\n"
        "    if (all(lessThan(abs(textureGrad(c, at, vec3(0.0), vec3(0.0)) - color), vec4(0.001)))) bits |= 32u;\n"
        "    if (all(lessThan(abs(textureLod(c, at, 3.0) - color), vec4(0.001)))) bits |= 64u;\n"
        "    if (textureSize(s, 0) == ivec3(8, 8, 3) && textureSize(c, 2) == ivec3(2, 2, 3)) bits |= 128u;\n    r[layer] = bits;\n}\n");
    const uint32_t *r = run(program, LAYERS, 1, 1);
    for (int k = 0; k < LAYERS; k++) {
        if (r[k] != 255) fprintf(stderr, "layer %d: 0x%x\n", k, r[k]);
        EXPECT(r[k] == 255);
    }
    done();
    glDeleteProgram(program);
    glDeleteTextures(2, textures);
}

// Drawn in the fragment stage (derivatives of its own): layer `layer`'s face looked at, colors by layer.
static void attached_layers(void) {
    GLuint texture, fb, target;
    glGenTextures(1, &texture);
    glGenTextures(1, &target);
    glGenFramebuffers(1, &fb);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, texture);
    glTexStorage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, 2, GL_RGBA8, SIDE, SIDE, LAYERS);
    nearest(GL_TEXTURE_CUBE_MAP_ARRAY_EXT);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    for (int level = 0; level < 2; level++) for (int layer = 0; layer < LAYERS; layer++) {
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, level, layer);
        EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        GLint got = -1;
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LAYER, &got);
        EXPECT(got == layer);
        glClearColor((float)layer * 10 / 255.0f, (float)level, 0.2f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    // Layer 7 copied over layer 16.
    copy_image(texture, GL_TEXTURE_CUBE_MAP_ARRAY_EXT, 0, 0, 0, 7, texture, GL_TEXTURE_CUBE_MAP_ARRAY_EXT, 0, 0, 0, 16, SIDE, SIDE, 1);
    NO_ERROR();
    for (int layer = 0; layer < LAYERS; layer++) {
        uint8_t pixel[4];
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, layer);
        glReadPixels(5, 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        EXPECT(pixel[0] == (layer == 16 ? 7 : layer) * 10 && pixel[1] == 0 && pixel[2] == 51 && pixel[3] == 255);
    }
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, target);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 16, 16);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    const GLenum stages[] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *texts[] = {
        "#version 310 es\nout highp vec2 at;\nvoid main() { at = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0; gl_Position = vec4(at, 0.0, 1.0); }\n",
        "#version 310 es\n#extension GL_EXT_texture_cube_map_array : require\nprecision highp float;\nprecision highp samplerCubeArray;\n"
        "layout(binding = 0) uniform samplerCubeArray s;\nuniform int layer;\nuniform float bias;\nin vec2 at;\nout vec4 color;\n" TOWARD
        "void main() { vec3 d = toward(ivec2(0), layer % 6, 1); vec3 side = abs(d.x) > 0.5 ? vec3(0.0, at) : abs(d.y) > 0.5 ? vec3(at.x, 0.0, at.y) : vec3(at, 0.0);\n"
        "    color = texture(s, vec4(d + 0.9 * side, float(layer / 6)), bias); }\n"};
    GLuint program = program_of(2, stages, texts);
    glUseProgram(program);
    glViewport(0, 0, 16, 16);
    for (int k = 0; k < 2 * LAYERS; k++) {
        const int layer = k % LAYERS, level = k / LAYERS;
        uint8_t pixels[16 * 16][4];
        glUniform1i(glGetUniformLocation(program, "layer"), layer);
        glUniform1f(glGetUniformLocation(program, "bias"), level ? 8.0f : 0.0f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        for (int p = 0; p < 256; p++) {
            EXPECT(pixels[p][0] == (layer == 16 && !level ? 7 : layer) * 10 && pixels[p][1] == level * 255);
        }
    }
    NO_ERROR();
    glDeleteProgram(program);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(1, &texture);
    glDeleteTextures(1, &target);
}

// Multisample arrays: each layer cleared to its own color, one sample of each written alone, every sample fetched.
static void multisampled(void) {
    enum { WIDE = 5, HIGH = 3, SLICES = 4, SAMPLES = 4 };
    GLuint texture, fb;
    glGenTextures(1, &texture);
    glGenFramebuffers(1, &fb);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_OES, texture);
    storage_multisample(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_OES, SAMPLES, GL_RGBA8, WIDE, HIGH, SLICES, GL_TRUE);
    GLint got[4] = {0};
    glGetIntegerv(GL_TEXTURE_BINDING_2D_MULTISAMPLE_ARRAY_OES, &got[0]);
    level_parameter(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_OES, 0, GL_TEXTURE_SAMPLES, &got[1]);
    level_parameter(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_OES, 0, GL_TEXTURE_DEPTH, &got[2]);
    level_parameter(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_OES, 0, GL_TEXTURE_FIXED_SAMPLE_LOCATIONS, &got[3]);
    EXPECT(got[0] == (GLint)texture && got[1] == SAMPLES && got[2] == SLICES && got[3] == 1);
    NO_ERROR();
    const GLenum stages[] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *texts[] = {
        "#version 310 es\nvoid main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0, 0.0, 1.0); }\n",
        "#version 310 es\nprecision highp float;\nout vec4 color;\nvoid main() { color = vec4(1.0); }\n"};
    GLuint white = program_of(2, stages, texts);
    PFNGLSAMPLEMASKIPROC sample_mask = (PFNGLSAMPLEMASKIPROC)eglGetProcAddress("glSampleMaski");
    glUseProgram(white);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glViewport(0, 0, WIDE, HIGH);
    for (int layer = 0; layer < SLICES; layer++) {
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, layer);
        EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
        glClearColor((float)(layer + 1) * 20 / 255.0f, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_SAMPLE_MASK);
        sample_mask(0, 1u << (layer % SAMPLES));
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_SAMPLE_MASK);
    }
    NO_ERROR();
    GLuint fetch = compute_of("#version 310 es\n#extension GL_OES_texture_storage_multisample_2d_array : require\nprecision highp float;\n"
        "precision highp int;\nprecision highp sampler2DMSArray;\nlayout(local_size_x = 1) in;\nlayout(std430, binding = 0) buffer R { uint r[]; };\n"
        "layout(binding = 0) uniform sampler2DMSArray s;\nvoid main() {\n    ivec3 p = ivec3(gl_WorkGroupID), n = textureSize(s);\n"
        "    for (int k = 0; k < 4; k++) r[k + 4 * (p.x + n.x * (p.y + n.y * p.z))] = uint(texelFetch(s, p, k).x * 255.0 + 0.5) + uint(n.z) * 256u;\n}\n");
    const uint32_t *r = run(fetch, WIDE, HIGH, SLICES);
    for (int k = 0; k < WIDE * HIGH * SLICES * SAMPLES; k++) {
        const int layer = k / SAMPLES / WIDE / HIGH;
        EXPECT(r[k] == (uint32_t)(k % SAMPLES == layer % SAMPLES ? 255 : (layer + 1) * 20) + SLICES * 256u);
    }
    done();
    storage_multisample(GL_TEXTURE_2D_MULTISAMPLE_ARRAY_OES, SAMPLES, GL_RGBA8, WIDE, HIGH, SLICES, GL_TRUE);
    ERROR_IS(GL_INVALID_OPERATION);        // (immutable)
    storage_multisample(GL_TEXTURE_2D_MULTISAMPLE, SAMPLES, GL_RGBA8, WIDE, HIGH, SLICES, GL_TRUE);
    ERROR_IS(GL_INVALID_ENUM);
    glDeleteProgram(fetch);
    glDeleteProgram(white);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(1, &texture);
}

static void states(GLuint sampling, GLuint texture) {
    GLint got = 0;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, texture);
    glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP_ARRAY_EXT, &got);
    EXPECT(got == (GLint)texture);
    // No texels: (0, 0, 0, 1).
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, 0);
    glUseProgram(sampling);
    glUniform1i(glGetUniformLocation(sampling, "level"), 0);
    const uint32_t *r = run(sampling, 1, 1, 1);
    EXPECT((r[0] & 0xffffff) == 0);
    done();
    glTexImage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, 0, GL_RGBA8, 4, 8, 6, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    ERROR_IS(GL_INVALID_VALUE);
    glTexImage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, 0, GL_RGBA8, 4, 4, 7, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    ERROR_IS(GL_INVALID_VALUE);
    GLuint other;
    glGenTextures(1, &other);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, other);
    glTexStorage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, 1, GL_RGBA8, 4, 4, 8);
    ERROR_IS(GL_INVALID_VALUE);
    glTexStorage3D(GL_TEXTURE_CUBE_MAP_ARRAY_EXT, 1, GL_RGBA8, 4, 8, 6);
    ERROR_IS(GL_INVALID_VALUE);
    glBindTexture(GL_TEXTURE_2D_ARRAY, other);
    ERROR_IS(GL_INVALID_OPERATION);
    glDeleteTextures(1, &other);
    // The uniforms' types.
    GLint size;
    GLenum type;
    char name[8];
    GLuint index;
    const char *names[] = {"s"};
    glGetUniformIndices(sampling, 1, names, &index);
    glGetActiveUniform(sampling, index, sizeof name, NULL, &size, &type, name);
    EXPECT(type == GL_UNSIGNED_INT_SAMPLER_CUBE_MAP_ARRAY_EXT && size == 1);
}

int main(void) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL));
    EGLint wanted_config[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted_config, &config, 1, &found) && found == 1);
    EGLint context_attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
    EGLint surface_attributes[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surface_attributes);
    EXPECT(context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context));
    dispatch = (PFNGLDISPATCHCOMPUTEPROC)eglGetProcAddress("glDispatchCompute");
    barrier = (PFNGLMEMORYBARRIERPROC)eglGetProcAddress("glMemoryBarrier");
    bind_image = (PFNGLBINDIMAGETEXTUREPROC)eglGetProcAddress("glBindImageTexture");
    level_parameter = (PFNGLGETTEXLEVELPARAMETERIVPROC)eglGetProcAddress("glGetTexLevelParameteriv");
    storage_multisample = (PFNGLTEXSTORAGE3DMULTISAMPLEOESPROC)eglGetProcAddress("glTexStorage3DMultisampleOES");
    copy_image = (PFNGLCOPYIMAGESUBDATAEXTPROC)eglGetProcAddress("glCopyImageSubDataEXT");
    EXPECT(dispatch && barrier && bind_image && level_parameter && storage_multisample && copy_image);
    const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
    EXPECT(strstr(extensions, "GL_EXT_texture_cube_map_array") && strstr(extensions, "GL_OES_texture_cube_map_array") &&
        strstr(extensions, "GL_OES_texture_storage_multisample_2d_array"));
    glGenBuffers(1, &results);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 16 * TEXELS, NULL, GL_DYNAMIC_COPY);
    GLuint sampling = sampler_program();
    GLuint first = texels(sampling, 0, LEVELS);
    // MoltenVK 1.4.1 gives images of several levels no atomic usage: their atomics reach the first layer alone.
    const char *target = getenv("TEZHIP_GL_TARGET");
    const int image_levels = target && !strcmp(target, "vulkan") ? 1 : 2;
    texels(sampling, 1, LEVELS);
    images(sampling, texels(sampling, 1, image_levels), image_levels);
    comparisons();
    attached_layers();
    multisampled();
    states(sampling, first);
    NO_ERROR();
    eglTerminate(display);
    puts("texture arrays: cube map arrays' and multisample arrays' texels, images, layers, copies and queries match");
    return 0;
}
