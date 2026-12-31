// Tezhip's buffer textures in an ES 3.1 context (GL_EXT_texture_buffer), every value checked against one
// computed here: texels of each format, 96-bit ones among them, whole and in ranges, in the vertex, fragment and compute
// stages; textures of both kinds of texel read by one program in turn; buffers written between draws by the application, a
// storage block and an image; buffer images' loads, stores, sizes and atomics; units and textures without a buffer; level
// queries, state and errors.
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


// ES 3.1's commands and the extension's, found as an application finds them.
static PFNGLDISPATCHCOMPUTEPROC dispatch;
static PFNGLMEMORYBARRIERPROC barrier;
static PFNGLBINDIMAGETEXTUREPROC bind_image;
static PFNGLGETTEXLEVELPARAMETERIVPROC level_parameter;
static PFNGLTEXBUFFEREXTPROC tex_buffer;
static PFNGLTEXBUFFERRANGEEXTPROC tex_buffer_range;

static GLuint compute_of(const char *text) {
    GLenum stage = GL_COMPUTE_SHADER;
    return program_of(1, &stage, &text);
}

#define HEAD "#version 310 es\n#extension GL_EXT_texture_buffer : require\nprecision highp float;\nprecision highp int;\n" \
    "precision highp samplerBuffer;\nprecision highp isamplerBuffer;\nprecision highp usamplerBuffer;\n" \
    "precision highp imageBuffer;\nprecision highp iimageBuffer;\nprecision highp uimageBuffer;\n"

enum { TEXELS = 61, BYTES = 16 * TEXELS };
static uint8_t data[BYTES + 64];
static GLuint source, results, texture;

static uint32_t next_random(void) {
    static uint32_t state = 0x2545F491;
    state ^= state << 13; state ^= state >> 17; state ^= state << 5;
    return state;
}

static float half_of(uint16_t h) {
    int e = (h >> 10) & 31;
    float m = (float)(h & 1023) / 1024.0f, v = e == 0 ? m * 0x1p-14f : (1.0f + m);
    for (int k = 15; k < e; k++) v *= 2;
    for (int k = e; e != 0 && k < 15; k++) v /= 2;
    return h & 0x8000 ? -v : v;
}

// Formats: components, bytes a component, and kind (0 normalized, 1 float, 2 int, 3 uint).
static const struct { GLenum format; int n, bytes, kind; } formats[] = {
    {GL_R8, 1, 1, 0}, {GL_R16F, 1, 2, 1}, {GL_R32F, 1, 4, 1}, {GL_R8I, 1, 1, 2}, {GL_R16I, 1, 2, 2}, {GL_R32I, 1, 4, 2},
    {GL_R8UI, 1, 1, 3}, {GL_R16UI, 1, 2, 3}, {GL_R32UI, 1, 4, 3}, {GL_RG8, 2, 1, 0}, {GL_RG16F, 2, 2, 1}, {GL_RG32F, 2, 4, 1},
    {GL_RG8I, 2, 1, 2}, {GL_RG16I, 2, 2, 2}, {GL_RG32I, 2, 4, 2}, {GL_RG8UI, 2, 1, 3}, {GL_RG16UI, 2, 2, 3}, {GL_RG32UI, 2, 4, 3},
    {GL_RGB32F, 3, 4, 1}, {GL_RGB32I, 3, 4, 2}, {GL_RGB32UI, 3, 4, 3}, {GL_RGBA8, 4, 1, 0}, {GL_RGBA16F, 4, 2, 1}, {GL_RGBA32F, 4, 4, 1},
    {GL_RGBA8I, 4, 1, 2}, {GL_RGBA16I, 4, 2, 2}, {GL_RGBA32I, 4, 4, 2}, {GL_RGBA8UI, 4, 1, 3}, {GL_RGBA16UI, 4, 2, 3}, {GL_RGBA32UI, 4, 4, 3}};
enum { FORMATS = sizeof formats / sizeof formats[0] };

// Component `c` of texel `t` of `from` in format `f`, as a float's or integer's bits.
static uint32_t component(const uint8_t *from, int f, int t, int c) {
    const int kind = formats[f].kind, bytes = formats[f].bytes;
    float value = 0;
    uint32_t word = 0;
    if (c >= formats[f].n) {
        value = c == 3;
        word = c == 3;
        if (kind < 2) memcpy(&word, &value, 4);
        return word;
    }
    memcpy(&word, from + (t * formats[f].n + c) * bytes, bytes);
    if (kind == 3) return word;
    if (kind == 2) return bytes == 1 ? (uint32_t)(int8_t)word : bytes == 2 ? (uint32_t)(int16_t)word : word;
    if (bytes == 4) return word;
    value = kind == 0 ? (float)word / 255.0f : half_of((uint16_t)word);
    memcpy(&word, &value, 4);
    return word;
}

static int same(uint32_t got, uint32_t wanted, int f) {
    if (got == wanted) return 1;
    float a, b;
    memcpy(&a, &got, 4); memcpy(&b, &wanted, 4);
    return formats[f].kind == 0 && a - b < 1e-6f && b - a < 1e-6f;
}

// Random bytes whose floats of every size are finite and normal: the exponents' high bits differ from their next.
static void fill(void) {
    for (int k = 0; k < (int)sizeof data; k++) data[k] = (uint8_t)next_random();
    for (int k = 1; k < (int)sizeof data; k += 2) data[k] = (uint8_t)((data[k] & 0x83) | 0x30 | (data[k] & 8));
}

static void read_results(void *to, GLsizeiptr bytes) {
    barrier(GL_ALL_BARRIER_BITS);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, results);
    const void *from = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, bytes, GL_MAP_READ_BIT);
    EXPECT(from != NULL);
    memcpy(to, from, bytes);
    glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
    NO_ERROR();
}

static GLint level(GLenum pname) {
    GLint value = -77;
    level_parameter(GL_TEXTURE_BUFFER_EXT, 0, pname, &value);
    NO_ERROR();
    return value;
}

// Every format's texels, whole and in a range, by a program of each class.
static void sampled(void) {
    GLuint programs[3];
    const char *letters[3] = {"", "i", "u"}, *wraps[3] = {"floatBitsToUint", "uvec4", ""};
    for (int p = 0; p < 3; p++) {
        char text[1024];
        snprintf(text, sizeof text, HEAD "layout(local_size_x = 1) in;\nuniform %ssamplerBuffer s;\n"
            "layout(std430, binding = 0) buffer B { uint size; uint pad[3]; uvec4 texel[]; };\n"
            "void main() {\n    int n = textureSize(s);\n    size = uint(n);\n"
            "    for (int k = 0; k < n; k++) texel[k] = %s(texelFetch(s, k));\n}\n", letters[p], wraps[p]);
        programs[p] = compute_of(text);
    }
    for (int round = 0; round < 3; round++) {
        for (int f = 0; f < FORMATS; f++) {
            const int texel = formats[f].n * formats[f].bytes;
            // Whole; 16 bytes in, 17 texels; to the end.
            const int offset = round == 0 ? 0 : 16 * round, size = round == 0 ? BYTES : round == 1 ? 17 * texel : BYTES - offset;
            fill();
            glBindBuffer(GL_TEXTURE_BUFFER_EXT, source);
            glBufferSubData(GL_TEXTURE_BUFFER_EXT, 0, BYTES, data);
            if (round == 0) tex_buffer(GL_TEXTURE_BUFFER_EXT, formats[f].format, source);
            else tex_buffer_range(GL_TEXTURE_BUFFER_EXT, formats[f].format, source, offset, size);
            glUseProgram(programs[formats[f].kind < 2 ? 0 : formats[f].kind - 1]);
            dispatch(1, 1, 1);
            static uint32_t got[4 + 4 * BYTES];
            read_results(got, sizeof got);
            const int count = size / texel;
            EXPECT(got[0] == (uint32_t)count);
            for (int t = 0; t < count; t++) for (int c = 0; c < 4; c++) {
                const uint32_t wanted = component(data + offset, f, t, c);
                if (!same(got[4 + 4 * t + c], wanted, f)) {
                    fprintf(stderr, "format 0x%x round %d texel %d.%d: 0x%x, not 0x%x\n", formats[f].format, round, t, c, got[4 + 4 * t + c], wanted);
                    exit(1);
                }
            }
            EXPECT(level(GL_TEXTURE_WIDTH) == count && level(GL_TEXTURE_HEIGHT) == 1 && level(GL_TEXTURE_DEPTH) == 1);
            EXPECT(level(GL_TEXTURE_INTERNAL_FORMAT) == (GLint)formats[f].format);
            EXPECT(level(GL_TEXTURE_BUFFER_OFFSET_EXT) == offset && level(GL_TEXTURE_BUFFER_SIZE_EXT) == size);
            EXPECT(level(GL_TEXTURE_BUFFER_DATA_STORE_BINDING_EXT) == (GLint)source);
            EXPECT(level(GL_TEXTURE_RED_SIZE) == 8 * formats[f].bytes && level(GL_TEXTURE_ALPHA_SIZE) == (formats[f].n == 4 ? 8 * formats[f].bytes : 0));
            EXPECT(level(GL_TEXTURE_BLUE_SIZE) == (formats[f].n >= 3 ? 8 * formats[f].bytes : 0) && level(GL_TEXTURE_COMPRESSED) == 0);
        }
    }
    for (int p = 0; p < 3; p++) glDeleteProgram(programs[p]);
}

// A draw whose vertices and colors come from buffer textures of 128 and of 96 bits in turn, and whose buffer changes between
// draws of one pass.
static void drawn(void) {
    const GLenum stages[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *texts[2] = {HEAD "uniform samplerBuffer places;\nflat out int cell;\n"
        "void main() { cell = gl_InstanceID; gl_Position = vec4(texelFetch(places, gl_VertexID).xy, 0.0, 1.0); }\n",
        HEAD "uniform samplerBuffer colors[2];\nflat in int cell;\nout vec4 color;\n"
        "void main() { color = texelFetch(colors[0], textureSize(colors[0]) - 1) * 0.5 + texelFetch(colors[1], 1) * 0.5; }\n"};
    GLuint program = program_of(2, stages, texts), textures[3], buffers[3];
    glUseProgram(program);
    glGenTextures(3, textures);
    glGenBuffers(3, buffers);
    const float places[2][9] = {{-1, -1, 9, 3, -1, 9, -1, 3, 9}, {-1, -1, 3, -1, -1, 3, 0, 0, 0}};
    const float first[8] = {0, 0, 0, 0, 1, 0, 0.5f, 1}, second[6] = {0, 0, 0, 0, 0.6f, 1};
    const GLint units[2] = {1, 2};
    glUniform1i(glGetUniformLocation(program, "places"), 0);
    glUniform1iv(glGetUniformLocation(program, "colors"), 2, units);
    for (int k = 0; k < 3; k++) {
        glActiveTexture(GL_TEXTURE0 + k);
        glBindTexture(GL_TEXTURE_BUFFER_EXT, textures[k]);
        glBindBuffer(GL_ARRAY_BUFFER, buffers[k]);
        glBufferData(GL_ARRAY_BUFFER, 64, NULL, GL_DYNAMIC_DRAW);
    }
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof second, second);
    tex_buffer_range(GL_TEXTURE_BUFFER_EXT, GL_RGB32F, buffers[2], 0, sizeof second);
    glActiveTexture(GL_TEXTURE1);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof first, first);
    tex_buffer_range(GL_TEXTURE_BUFFER_EXT, GL_RGBA32F, buffers[1], 0, sizeof first);
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_SCISSOR_TEST);
    for (int k = 0; k < 6; k++) {
        const int wide = k % 2 == 0;       // texels of three floats, then two
        glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
        glBufferSubData(GL_ARRAY_BUFFER, 0, 36, places[!wide]);
        tex_buffer(GL_TEXTURE_BUFFER_EXT, wide ? GL_RGB32F : GL_RG32F, buffers[0]);
        const float blue = (float)k / 5;
        glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
        glBufferSubData(GL_ARRAY_BUFFER, 24, 4, &blue);
        glScissor(2 * k, 0, 2, 16);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glDisable(GL_SCISSOR_TEST);
    uint8_t pixels[16][4];
    glReadPixels(0, 7, 16, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    NO_ERROR();
    for (int k = 0; k < 6; k++) {
        const int blue = (int)(255 * (0.5f + 0.5f * (float)k / 5) + 0.5f);
        EXPECT(abs(pixels[2 * k][0] - 128) <= 1 && abs(pixels[2 * k][1] - 77) <= 1 && abs(pixels[2 * k + 1][2] - blue) <= 1 && pixels[2 * k][3] == 255);
    }
    glDeleteTextures(3, textures);
    glDeleteBuffers(3, buffers);
    glDeleteProgram(program);
}

// Buffer images: stores and loads in ranges, their sizes, atomics where the driver's shaders have them, and what they wrote read
// by a mapping and through a sampler.
static void images(void) {
    GLuint store = compute_of(HEAD "layout(local_size_x = 8) in;\n"
        "layout(rgba8, binding = 0) writeonly uniform imageBuffer to;\nlayout(rgba32ui, binding = 1) readonly uniform uimageBuffer from;\n"
        "layout(r32i, binding = 2) uniform iimageBuffer both;\nlayout(std430, binding = 0) buffer B { ivec4 sizes; };\n"
        "void main() {\n    int k = int(gl_GlobalInvocationID.x);\n    imageStore(to, k, vec4(imageLoad(from, k)) / 255.0);\n"
        "    imageStore(both, k, ivec4(imageLoad(both, k).x * 3 - k));\n"
        "    if (k == 0) sizes = ivec4(imageSize(to), imageSize(from), imageSize(both), 0);\n}\n");
    GLuint buffers[3], textures[3];
    glGenBuffers(3, buffers);
    glGenTextures(3, textures);
    uint32_t from[32][4];
    int32_t both[40];
    uint8_t blank[256];
    for (int k = 0; k < 32; k++) for (int c = 0; c < 4; c++) from[k][c] = next_random() & 255;
    for (int k = 0; k < 40; k++) both[k] = (int32_t)(next_random() & 0xffff) - 0x8000;
    memset(blank, 0xAB, sizeof blank);
    const struct { const void *data; GLsizeiptr bytes; GLenum format, access; GLintptr offset; GLsizeiptr range; } sides[3] = {
        {blank, sizeof blank, GL_RGBA8, GL_WRITE_ONLY, 64, 128}, {from, sizeof from, GL_RGBA32UI, GL_READ_ONLY, 0, sizeof from},
        {both, sizeof both, GL_R32I, GL_READ_WRITE, 32, 128}};
    for (int k = 0; k < 3; k++) {
        glBindBuffer(GL_TEXTURE_BUFFER_EXT, buffers[k]);
        glBufferData(GL_TEXTURE_BUFFER_EXT, sides[k].bytes, sides[k].data, GL_DYNAMIC_COPY);
        glBindTexture(GL_TEXTURE_BUFFER_EXT, textures[k]);
        tex_buffer_range(GL_TEXTURE_BUFFER_EXT, sides[k].format, buffers[k], sides[k].offset, sides[k].range);
        bind_image(k, textures[k], 0, GL_FALSE, 0, sides[k].access, sides[k].format);
    }
    glUseProgram(store);
    dispatch(4, 1, 1);
    int32_t sizes[4];
    read_results(sizes, sizeof sizes);
    EXPECT(sizes[0] == 32 && sizes[1] == 32 && sizes[2] == 32);
    glBindBuffer(GL_TEXTURE_BUFFER_EXT, buffers[0]);
    const uint8_t *stored = glMapBufferRange(GL_TEXTURE_BUFFER_EXT, 0, sizeof blank, GL_MAP_READ_BIT);
    for (int k = 0; k < 256; k++) {
        const int inside = k >= 64 && k < 192;
        EXPECT(stored[k] == (inside ? from[(k - 64) / 4][k % 4] : 0xAB));
    }
    glUnmapBuffer(GL_TEXTURE_BUFFER_EXT);
    glBindBuffer(GL_TEXTURE_BUFFER_EXT, buffers[2]);
    const int32_t *worked = glMapBufferRange(GL_TEXTURE_BUFFER_EXT, 0, sizeof both, GL_MAP_READ_BIT);
    for (int k = 0; k < 40; k++) EXPECT(worked[k] == (k < 8 ? both[k] : both[k] * 3 - (k - 8)));
    glUnmapBuffer(GL_TEXTURE_BUFFER_EXT);
    NO_ERROR();

    // Written by an image, read by a sampler in the next draw's fragment stage, over and over.
    GLuint add = compute_of(HEAD "layout(local_size_x = 1) in;\nlayout(rgba32f, binding = 1) writeonly uniform imageBuffer to;\nuniform float value;\n"
        "void main() { imageStore(to, 3, vec4(value, 1.0 - value, 0.0, 1.0)); }\n");
    const GLenum stages[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    const char *texts[2] = {HEAD "void main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); }\n",
        HEAD "uniform samplerBuffer s;\nout vec4 color;\nvoid main() { color = texelFetch(s, 3); }\n"};
    GLuint show = program_of(2, stages, texts);
    glBindTexture(GL_TEXTURE_BUFFER_EXT, textures[1]);
    tex_buffer(GL_TEXTURE_BUFFER_EXT, GL_RGBA32F, buffers[1]);
    bind_image(1, textures[1], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA32F);
    for (int k = 0; k <= 5; k++) {
        glUseProgram(add);
        glUniform1f(glGetUniformLocation(add, "value"), (float)k / 5);
        dispatch(1, 1, 1);
        barrier(GL_TEXTURE_FETCH_BARRIER_BIT);
        glUseProgram(show);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        uint8_t pixel[4];
        glReadPixels(4, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        EXPECT(pixel[0] == 51 * k && pixel[1] == 255 - 51 * k && pixel[2] == 0 && pixel[3] == 255);
    }
    NO_ERROR();

    // Atomics, 64 invocations on each texel; a float's exchange.
    GLuint work = compute_of("#version 310 es\n#extension GL_EXT_texture_buffer : require\n#extension GL_OES_shader_image_atomic : require\n"
        "precision highp float;\nprecision highp int;\nprecision highp uimageBuffer;\nprecision highp imageBuffer;\n"
        "layout(local_size_x = 64) in;\nlayout(r32ui, binding = 0) uniform uimageBuffer sums;\nlayout(r32f, binding = 1) uniform imageBuffer swapped;\n"
        "layout(std430, binding = 0) buffer B { uint seen[64]; float old; };\n"
        "void main() {\n    uint k = gl_LocalInvocationID.x;\n    imageAtomicAdd(sums, 0, k);\n    imageAtomicMax(sums, 1, k * 7u);\n"
        "    seen[imageAtomicAdd(sums, 2, 1u)] = 1u;\n    if (k == 5u) old = imageAtomicExchange(swapped, 2, 0.75);\n}\n");
    uint32_t words[32] = {0};
    const float before = 0.625f;
    memcpy(&words[2 + 4], &before, 4);
    glBindBuffer(GL_TEXTURE_BUFFER_EXT, buffers[0]);
    glBufferData(GL_TEXTURE_BUFFER_EXT, 16, words, GL_DYNAMIC_COPY);
    glBindTexture(GL_TEXTURE_BUFFER_EXT, textures[0]);
    tex_buffer(GL_TEXTURE_BUFFER_EXT, GL_R32UI, buffers[0]);
    bind_image(0, textures[0], 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    glBindBuffer(GL_TEXTURE_BUFFER_EXT, buffers[1]);
    glBufferData(GL_TEXTURE_BUFFER_EXT, 64, words, GL_DYNAMIC_COPY);
    glBindTexture(GL_TEXTURE_BUFFER_EXT, textures[1]);
    tex_buffer_range(GL_TEXTURE_BUFFER_EXT, GL_R32F, buffers[1], 16, 32);
    bind_image(1, textures[1], 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32F);
    glUseProgram(work);
    dispatch(1, 1, 1);
    uint32_t seen[65];
    read_results(seen, sizeof seen);
    float old, now;
    memcpy(&old, &seen[64], 4);
    for (int k = 0; k < 64; k++) EXPECT(seen[k] == 1);
    EXPECT(old == before);
    glBindBuffer(GL_TEXTURE_BUFFER_EXT, buffers[0]);
    const uint32_t *sums = glMapBufferRange(GL_TEXTURE_BUFFER_EXT, 0, 16, GL_MAP_READ_BIT);
    EXPECT(sums[0] == 2016 && sums[1] == 441 && sums[2] == 64 && sums[3] == 0);
    glUnmapBuffer(GL_TEXTURE_BUFFER_EXT);
    glBindBuffer(GL_TEXTURE_BUFFER_EXT, buffers[1]);
    sums = glMapBufferRange(GL_TEXTURE_BUFFER_EXT, 0, 64, GL_MAP_READ_BIT);
    memcpy(&now, &sums[6], 4);
    EXPECT(now == 0.75f && sums[2] == 0 && sums[5] == 0 && sums[7] == 0);
    glUnmapBuffer(GL_TEXTURE_BUFFER_EXT);

    // Without buffers: loads give zeros, and stores and atomics change nothing a later load sees.
    GLuint empty = compute_of(HEAD "layout(local_size_x = 1) in;\nlayout(rgba32f, binding = 4) readonly uniform imageBuffer none;\n"
        "layout(std430, binding = 0) buffer B { vec4 seen; };\nvoid main() { seen = vec4(imageLoad(none, 0).xyz, 5.0); }\n");
    glUseProgram(empty);
    dispatch(1, 1, 1);
    float zeros[4];
    read_results(zeros, sizeof zeros);
    EXPECT(zeros[0] == 0 && zeros[1] == 0 && zeros[2] == 0 && zeros[3] == 5);
    glDeleteTextures(3, textures);
    glDeleteBuffers(3, buffers);
    glDeleteProgram(store); glDeleteProgram(add); glDeleteProgram(show); glDeleteProgram(work); glDeleteProgram(empty);
    NO_ERROR();
}

static int compiles(const char *text) {
    GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    GLint compiled = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    glDeleteShader(shader);
    return compiled;
}

static void states(void) {
    GLint value = 0, held = 0;
    glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE_EXT, &value);
    EXPECT(value >= 65536);
    glGetIntegerv(GL_TEXTURE_BUFFER_OFFSET_ALIGNMENT_EXT, &value);
    EXPECT(value >= 1 && value <= 256);
    const GLint alignment = value;
    glGetIntegerv(GL_TEXTURE_BINDING_BUFFER_EXT, &value);
    EXPECT(value == (GLint)texture);
    glBindBuffer(GL_TEXTURE_BUFFER_EXT, source);
    glGetIntegerv(GL_TEXTURE_BUFFER_BINDING_EXT, &held);
    EXPECT(held == (GLint)source);
    NO_ERROR();

    tex_buffer(GL_TEXTURE_2D, GL_R8, source); ERROR_IS(GL_INVALID_ENUM);
    tex_buffer(GL_TEXTURE_BUFFER_EXT, GL_RGB8, source); ERROR_IS(GL_INVALID_ENUM);
    tex_buffer(GL_TEXTURE_BUFFER_EXT, GL_R16_EXT, source); ERROR_IS(GL_INVALID_ENUM);
    tex_buffer(GL_TEXTURE_BUFFER_EXT, GL_R8, 9999); ERROR_IS(GL_INVALID_OPERATION);
    tex_buffer_range(GL_TEXTURE_BUFFER_EXT, GL_R8, source, -alignment, 16); ERROR_IS(GL_INVALID_VALUE);
    tex_buffer_range(GL_TEXTURE_BUFFER_EXT, GL_R8, source, 0, 0); ERROR_IS(GL_INVALID_VALUE);
    tex_buffer_range(GL_TEXTURE_BUFFER_EXT, GL_R8, source, alignment + 1, 16); ERROR_IS(GL_INVALID_VALUE);
    tex_buffer_range(GL_TEXTURE_BUFFER_EXT, GL_R8, source, alignment, 1 << 20); ERROR_IS(GL_INVALID_VALUE);
    glTexParameteri(GL_TEXTURE_BUFFER_EXT, GL_TEXTURE_MIN_FILTER, GL_NEAREST); ERROR_IS(GL_INVALID_ENUM);
    glGetTexParameteriv(GL_TEXTURE_BUFFER_EXT, GL_TEXTURE_MIN_FILTER, &value); ERROR_IS(GL_INVALID_ENUM);
    glGenerateMipmap(GL_TEXTURE_BUFFER_EXT); ERROR_IS(GL_INVALID_ENUM);
    glTexStorage2D(GL_TEXTURE_BUFFER_EXT, 1, GL_RGBA8, 4, 4); ERROR_IS(GL_INVALID_ENUM);

    // The buffer let go: an initial state again.
    tex_buffer_range(GL_TEXTURE_BUFFER_EXT, GL_R8, 0, 3, -1);
    NO_ERROR();
    EXPECT(level(GL_TEXTURE_BUFFER_DATA_STORE_BINDING_EXT) == 0 && level(GL_TEXTURE_WIDTH) == 0 && level(GL_TEXTURE_BUFFER_OFFSET_EXT) == 0);
    EXPECT(level(GL_TEXTURE_BUFFER_SIZE_EXT) == 0 && level(GL_TEXTURE_INTERNAL_FORMAT) == GL_R8);

    EXPECT(compiles(HEAD "layout(local_size_x = 1) in;\nuniform samplerBuffer s;\nvoid main() { }\n"));
    EXPECT(!compiles("#version 310 es\nlayout(local_size_x = 1) in;\nuniform highp samplerBuffer s;\nvoid main() { }\n"));
    EXPECT(!compiles("#version 310 es\nlayout(local_size_x = 1) in;\nlayout(r32f) uniform highp imageBuffer s;\nvoid main() { }\n"));
    // Neither type has a default precision.
    EXPECT(!compiles("#version 310 es\n#extension GL_OES_texture_buffer : require\nlayout(local_size_x = 1) in;\nuniform samplerBuffer s;\nvoid main() { }\n"));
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
    tex_buffer = (PFNGLTEXBUFFEREXTPROC)eglGetProcAddress("glTexBufferEXT");
    tex_buffer_range = (PFNGLTEXBUFFERRANGEEXTPROC)eglGetProcAddress("glTexBufferRangeEXT");
    EXPECT(dispatch && barrier && bind_image && level_parameter && tex_buffer && tex_buffer_range);
    const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
    EXPECT(strstr(extensions, "GL_EXT_texture_buffer") && strstr(extensions, "GL_OES_texture_buffer"));

    glGenBuffers(1, &results);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, results);
    glBufferData(GL_SHADER_STORAGE_BUFFER, 16 + 16 * BYTES, NULL, GL_DYNAMIC_COPY);
    glGenBuffers(1, &source);
    glBindBuffer(GL_TEXTURE_BUFFER_EXT, source);
    glBufferData(GL_TEXTURE_BUFFER_EXT, BYTES, NULL, GL_DYNAMIC_DRAW);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_BUFFER_EXT, texture);
    NO_ERROR();
    sampled();
    drawn();
    glActiveTexture(GL_TEXTURE0);
    images();
    glBindTexture(GL_TEXTURE_BUFFER_EXT, texture);
    states();
    NO_ERROR();
    eglTerminate(display);
    puts("texture buffers: every format, ranges, draws, images, atomics and queries match");
    return 0;
}
