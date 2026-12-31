// Tezhip's geometry stage in ES 3.1 contexts (GL_EXT_geometry_shader, GL_EXT_geometry_point_size) and in ES 3.2 ones:
// strips' input order, direct, indexed, restarted and indirect, captured; layers, invocations and
// primitive ids drawn; a stage that emits nothing; storage writes counted once whatever captures and rasterizes; separate
// programs; layered framebuffers' completeness; limits and errors. Host Vulkan has no geometry stage: its refusals.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d (ES 3.%d): expected %s\n", __FILE__, __LINE__, minor, #condition); exit(1); } } while (0)
#define NO_ERROR() do { GLenum e = glGetError(); if (e != GL_NO_ERROR) { fprintf(stderr, "%s:%d (ES 3.%d): GL error 0x%x\n", __FILE__, __LINE__, minor, e); exit(1); } } while (0)
#define ERROR_IS(wanted) do { GLenum e = glGetError(); if (e != (wanted)) { fprintf(stderr, "%s:%d (ES 3.%d): GL error 0x%x, expected %s\n", __FILE__, __LINE__, minor, e, #wanted); exit(1); } } while (0)

static int minor;
static PFNGLFRAMEBUFFERTEXTUREEXTPROC framebuffer_texture;
#define ENTRY(type, name) type name = (type)eglGetProcAddress(#name); EXPECT(name)

static const char *shader_text(const char *text) {
    static char made[4][8192];
    static int next;
    char *out = made[next = (next + 1) % 4];
    snprintf(out, sizeof made[0], "#version 3%d0 es\n%sprecision highp float;\nprecision highp int;\n%s", minor,
        minor == 2 ? "#extension GL_EXT_geometry_point_size : require\n" : "#extension GL_EXT_geometry_shader : require\n#extension GL_EXT_geometry_point_size : require\n", text);
    return out;
}

static GLuint built(const char *vertex, const char *geometry, const char *fragment, const char *captured, int separable) {
    const GLenum stages[] = {GL_VERTEX_SHADER, GL_GEOMETRY_SHADER_EXT, GL_FRAGMENT_SHADER};
    const char *texts[] = {vertex, geometry, fragment};
    GLuint program = glCreateProgram();
    char log[4096];
    GLint good = 0;
    if (separable) { ENTRY(PFNGLPROGRAMPARAMETERIPROC, glProgramParameteri); glProgramParameteri(program, GL_PROGRAM_SEPARABLE, GL_TRUE); }
    if (captured) glTransformFeedbackVaryings(program, 1, &captured, GL_INTERLEAVED_ATTRIBS);
    for (int k = 0; k < 3; k++) {
        if (!texts[k]) continue;
        const char *text = shader_text(texts[k]);
        GLuint shader = glCreateShader(stages[k]);
        glShaderSource(shader, 1, &text, NULL);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
        if (!good) { glGetShaderInfoLog(shader, sizeof log, NULL, log); fprintf(stderr, "compile failed:\n%s\n%s\n", log, text); exit(1); }
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &good);
    if (!good) { glGetProgramInfoLog(program, sizeof log, NULL, log); fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    NO_ERROR();
    return program;
}

static const char *plain_fragment = "layout(location = 0) out vec4 color;\nvoid main() { color = vec4(1.0); }\n";
static const char *numbered_vertex = "flat out int id;\nvoid main() { id = gl_VertexID; gl_Position = vec4(0.0, 0.0, 0.0, 1.0); gl_PointSize = 1.0; }\n";

static GLuint buffer_of(GLenum target, const void *bytes, GLsizeiptr size) {
    GLuint made;
    glGenBuffers(1, &made);
    glBindBuffer(target, made);
    glBufferData(target, size, bytes, GL_DYNAMIC_COPY);
    return made;
}

enum { draws_arrays, draws_elements, draws_arrays_indirect, draws_elements_indirect };

// The vertex ids `mode`'s primitives give a stage of `corners` inputs, captured, against `wanted`.
static void order(const char *layout, int corners, GLenum mode, int how, const uint16_t *indices, int count, const int *wanted, int primitives) {
    ENTRY(PFNGLDRAWARRAYSINDIRECTPROC, glDrawArraysIndirect);
    ENTRY(PFNGLDRAWELEMENTSINDIRECTPROC, glDrawElementsIndirect);
    char text[1024];
    snprintf(text, sizeof text, "layout(%s) in;\nlayout(points, max_vertices = 6) out;\nflat in int id[];\nflat out ivec2 seen;\n"
        "void main() { for (int k = 0; k < gl_in.length(); k++) { seen = ivec2(id[k], gl_PrimitiveIDIn); gl_Position = gl_in[k].gl_Position; EmitVertex(); EndPrimitive(); } }\n", layout);
    GLuint program = built(numbered_vertex, text, plain_fragment, "seen", 0), array, index = 0, args = 0, out, query;
    int32_t blank[128];
    memset(blank, 0x55, sizeof blank);
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    if (indices) index = buffer_of(GL_ELEMENT_ARRAY_BUFFER, indices, count * 2);
    out = buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, blank, sizeof blank);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, out);
    const uint32_t words[5] = {(uint32_t)count, 1, 0, 0, 0};
    if (how >= draws_arrays_indirect) args = buffer_of(GL_DRAW_INDIRECT_BUFFER, words, sizeof words);
    glUseProgram(program);
    glEnable(GL_RASTERIZER_DISCARD);
    glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    glGenQueries(1, &query);
    glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, query);
    glBeginTransformFeedback(GL_POINTS);
    if (how == draws_arrays) glDrawArrays(mode, 0, count);
    if (how == draws_elements) glDrawElements(mode, count, GL_UNSIGNED_SHORT, NULL);
    if (how == draws_arrays_indirect) glDrawArraysIndirect(mode, NULL);
    if (how == draws_elements_indirect) glDrawElementsIndirect(mode, GL_UNSIGNED_SHORT, NULL);
    glEndTransformFeedback();
    glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
    glDisable(GL_RASTERIZER_DISCARD);
    glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
    NO_ERROR();
    GLuint written = 0;
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &written);
    EXPECT((int)written == corners * primitives);
    const int32_t *seen = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof blank, GL_MAP_READ_BIT);
    EXPECT(seen);
    for (int k = 0; k < corners * primitives; k++) {
        if (seen[2 * k] != wanted[k] || seen[2 * k + 1] != k / corners) {
            fprintf(stderr, "ES 3.%d: %s, mode 0x%x, draw %d: input %d of primitive %d is vertex %d of %d, expected %d\n", minor, layout, mode, how, k % corners,
                k / corners, seen[2 * k], seen[2 * k + 1], wanted[k]);
            exit(1);
        }
    }
    EXPECT(seen[2 * corners * primitives] == 0x55555555);
    glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
    glDeleteQueries(1, &query);
    glDeleteProgram(program);
    glDeleteVertexArrays(1, &array);
    glDeleteBuffers(1, &out);
    if (index) glDeleteBuffers(1, &index);
    if (args) glDeleteBuffers(1, &args);
    NO_ERROR();
}

static void orders(void) {
    // GL's tables (ES 3.2, 10.1): an odd triangle of a strip starts at its second vertex.
    const int strip[] = {0, 1, 2, 2, 1, 3, 2, 3, 4}, adjacent[] = {0, 1, 2, 3, 1, 2, 3, 4};
    const int around[] = {0, 1, 2, 6, 4, 3, 4, 0, 2, 5, 6, 7};
    const uint16_t indices[] = {9, 7, 5, 3, 1}, restarted[] = {9, 7, 5, 3, 0xffff, 4, 6, 8, 2};
    const int indexed[] = {9, 7, 5, 5, 7, 3, 5, 3, 1}, again[] = {9, 7, 5, 5, 7, 3, 4, 6, 8, 8, 6, 2};
    const int lines[] = {9, 7, 5, 3, 7, 5, 3, 1};
    order("triangles", 3, GL_TRIANGLE_STRIP, draws_arrays, NULL, 5, strip, 3);
    order("triangles", 3, GL_TRIANGLE_STRIP, draws_arrays_indirect, NULL, 5, strip, 3);
    order("triangles", 3, GL_TRIANGLE_STRIP, draws_elements, indices, 5, indexed, 3);
    order("triangles", 3, GL_TRIANGLE_STRIP, draws_elements_indirect, indices, 5, indexed, 3);
    order("triangles", 3, GL_TRIANGLE_STRIP, draws_elements, restarted, 9, again, 4);
    order("lines_adjacency", 4, GL_LINE_STRIP_ADJACENCY_EXT, draws_arrays, NULL, 5, adjacent, 2);
    order("lines_adjacency", 4, GL_LINE_STRIP_ADJACENCY_EXT, draws_elements, indices, 5, lines, 2);
    order("triangles_adjacency", 6, GL_TRIANGLE_STRIP_ADJACENCY_EXT, draws_arrays, NULL, 8, around, 2);
}

// A quad an invocation, each to its own layer, its half colored by its primitive id.
static void layers(void) {
    GLuint program = built("void main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); gl_PointSize = 1.0; }\n",
        "layout(points, invocations = 3) in;\nlayout(triangle_strip, max_vertices = 4) out;\nflat out int from;\n"
        "void main() {\n    for (int k = 0; k < 4; k++) {\n        from = gl_InvocationID * 10 + gl_PrimitiveIDIn;\n        gl_Layer = gl_InvocationID + 1;\n"
        "        gl_PrimitiveID = 40 + gl_PrimitiveIDIn;\n        float side = float(gl_PrimitiveIDIn) - 1.0;\n"
        "        gl_Position = vec4(side + float(k & 1), float(k >> 1) * 2.0 - 1.0, 0.0, 1.0);\n        EmitVertex();\n    }\n}\n",
        "flat in int from;\nlayout(location = 0) out ivec4 color;\nvoid main() { color = ivec4(from, gl_PrimitiveID, gl_Layer, 1); }\n", NULL, 0);
    GLuint array, texture, fb;
    const GLint zero[4] = {-7, -7, -7, -7};
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA32I, 8, 8, 5);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    framebuffer_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    GLint layered = 0;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_LAYERED_EXT, &layered);
    EXPECT(layered == 1);
    glViewport(0, 0, 8, 8);
    glClearBufferiv(GL_COLOR, 0, zero);
    glUseProgram(program);
    glDrawArrays(GL_POINTS, 0, 2);
    NO_ERROR();
    for (int layer = 0; layer < 5; layer++) {
        GLint pixels[64][4];
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, layer);
        glReadPixels(0, 0, 8, 8, GL_RGBA_INTEGER, GL_INT, pixels);
        for (int k = 0; k < 64; k++) {
            const int id = k % 8 / 4, drawn = layer >= 1 && layer <= 3;
            const GLint want[4] = {drawn ? 10 * (layer - 1) + id : -7, drawn ? 40 + id : -7, drawn ? layer : -7, drawn ? 1 : -7};
            if (memcmp(want, pixels[k], sizeof want)) {
                fprintf(stderr, "ES 3.%d: layer %d pixel %d has %d %d %d, expected %d %d %d\n", minor, layer, k, pixels[k][0], pixels[k][1], pixels[k][2], want[0], want[1], want[2]);
                exit(1);
            }
        }
    }
    // Layered attachments of two kinds of texture, or beside one that is not, are incomplete.
    GLuint other;
    glGenTextures(1, &other);
    glBindTexture(GL_TEXTURE_3D, other);
    glTexStorage3D(GL_TEXTURE_3D, 1, GL_RGBA32I, 8, 8, 5);
    framebuffer_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0);
    framebuffer_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, other, 0);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS_EXT);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, texture, 0, 1);
    EXPECT(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS_EXT);
    NO_ERROR();
    framebuffer_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, 0x7ffffff, 0);
    ERROR_IS(GL_INVALID_VALUE);
    framebuffer_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 1);
    ERROR_IS(GL_INVALID_VALUE);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(1, &texture);
    glDeleteTextures(1, &other);
    glDeleteProgram(program);
    glDeleteVertexArrays(1, &array);
    NO_ERROR();
}

// A stage's storage and atomic writes happen once a primitive: drawing, capturing, and both. One that emits nothing draws nothing.
static void writes(void) {
    ENTRY(PFNGLMEMORYBARRIERPROC, glMemoryBarrier);
    GLuint program = built(numbered_vertex,
        "layout(points) in;\nlayout(points, max_vertices = 1) out;\nflat in int id[];\nflat out int kept;\n"
        "layout(std430, binding = 0) buffer Counts { uint all; uint each[]; };\n"
        "void main() { atomicAdd(all, 1u); each[id[0]]++; kept = id[0]; gl_Position = gl_in[0].gl_Position; gl_PointSize = 1.0; EmitVertex(); }\n",
        plain_fragment, "kept", 0);
    GLuint array, out, counts, texture, fb;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glViewport(0, 0, 4, 4);
    glUseProgram(program);
    for (int way = 0; way < 4; way++) {
        const int capturing = way & 1, discarding = way >> 1;
        const uint32_t none[8] = {0};
        counts = buffer_of(GL_SHADER_STORAGE_BUFFER, none, sizeof none);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, counts);
        out = buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, none, sizeof none);
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, out);
        if (discarding) glEnable(GL_RASTERIZER_DISCARD);
        if (capturing) glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 5);
        if (capturing) glEndTransformFeedback();
        glDisable(GL_RASTERIZER_DISCARD);
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        const uint32_t *seen = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof none, GL_MAP_READ_BIT);
        EXPECT(seen);
        for (int k = 0; k < 6; k++) {
            if (seen[k] != (k ? 1u : 5u)) { fprintf(stderr, "ES 3.%d: way %d: count %d is %u\n", minor, way, k, seen[k]); exit(1); }
        }
        glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
        const int32_t *kept = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof none, GL_MAP_READ_BIT);
        EXPECT(kept);
        for (int k = 0; k < 5; k++) EXPECT(kept[k] == (capturing ? k : 0));
        glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
        glDeleteBuffers(1, &counts);
        glDeleteBuffers(1, &out);
        NO_ERROR();
    }
    glDeleteProgram(program);
    program = built(numbered_vertex, "layout(points) in;\nlayout(triangle_strip, max_vertices = 0) out;\nvoid main() { EndPrimitive(); }\n", plain_fragment, NULL, 0);
    glUseProgram(program);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_POINTS, 0, 3);
    uint8_t pixels[16][4];
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (int k = 0; k < 16; k++) EXPECT(pixels[k][0] == 0);
    glDeleteProgram(program);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(1, &texture);
    glDeleteVertexArrays(1, &array);
    NO_ERROR();
}

// A geometry program of its own in a pipeline between others; a pipeline of it without a vertex stage draws nothing but an error.
static void separate(void) {
    ENTRY(PFNGLGENPROGRAMPIPELINESPROC, glGenProgramPipelines);
    ENTRY(PFNGLBINDPROGRAMPIPELINEPROC, glBindProgramPipeline);
    ENTRY(PFNGLUSEPROGRAMSTAGESPROC, glUseProgramStages);
    ENTRY(PFNGLDELETEPROGRAMPIPELINESPROC, glDeleteProgramPipelines);
    GLuint vertex = built("layout(location = 1) out float share;\nout gl_PerVertex { vec4 gl_Position; float gl_PointSize; };\n"
        "void main() { share = 0.25; gl_Position = vec4(0.0, 0.0, 0.0, 1.0); gl_PointSize = 1.0; }\n", NULL, NULL, NULL, 1);
    GLuint geometry = built(NULL, "layout(points) in;\nlayout(triangle_strip, max_vertices = 3) out;\n"
        "in gl_PerVertex { vec4 gl_Position; float gl_PointSize; } gl_in[];\nout gl_PerVertex { vec4 gl_Position; };\n"
        "layout(location = 1) in float share[];\nlayout(location = 0) out vec2 made;\n"
        "void main() { for (int k = 0; k < 3; k++) { made = vec2(share[0], 0.75); gl_Position = gl_in[0].gl_Position + vec4(float(k & 1) * 4.0 - 1.0, float(k >> 1) * 4.0 - 1.0, 0.0, 0.0); EmitVertex(); } }\n",
        NULL, NULL, 1);
    GLuint fragment = built(NULL, NULL, "layout(location = 0) in vec2 made;\nlayout(location = 0) out vec4 color;\nvoid main() { color = vec4(made, 0.0, 1.0); }\n", NULL, 1);
    GLuint pipeline, array, texture, fb;
    GLint invocations = 0;
    glGetProgramiv(geometry, GL_GEOMETRY_SHADER_INVOCATIONS_EXT, &invocations);
    EXPECT(invocations == 1);
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glViewport(0, 0, 4, 4);
    glUseProgram(0);
    glGenProgramPipelines(1, &pipeline);
    glBindProgramPipeline(pipeline);
    glUseProgramStages(pipeline, GL_GEOMETRY_SHADER_BIT_EXT, geometry);
    glUseProgramStages(pipeline, GL_FRAGMENT_SHADER_BIT, fragment);
    NO_ERROR();
    glDrawArrays(GL_POINTS, 0, 1);
    ERROR_IS(GL_INVALID_OPERATION);
    glUseProgramStages(pipeline, GL_VERTEX_SHADER_BIT, vertex);
    glDrawArrays(GL_POINTS, 0, 1);
    NO_ERROR();
    uint8_t pixels[16][4];
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (int k = 0; k < 16; k++) EXPECT(pixels[k][0] == 64 && pixels[k][1] == 191 && pixels[k][3] == 255);
    glDrawArrays(GL_LINES, 0, 2);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindProgramPipeline(0);
    glDeleteProgramPipelines(1, &pipeline);
    glDeleteProgram(vertex);
    glDeleteProgram(geometry);
    glDeleteProgram(fragment);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(1, &texture);
    glDeleteVertexArrays(1, &array);
    NO_ERROR();
}

static void limits(void) {
    const struct { GLenum name; GLint least; } known[] = {{GL_MAX_GEOMETRY_INPUT_COMPONENTS_EXT, 64}, {GL_MAX_GEOMETRY_OUTPUT_COMPONENTS_EXT, 64},
        {GL_MAX_GEOMETRY_OUTPUT_VERTICES_EXT, 256}, {GL_MAX_GEOMETRY_TOTAL_OUTPUT_COMPONENTS_EXT, 1024}, {GL_MAX_GEOMETRY_SHADER_INVOCATIONS_EXT, 32},
        {GL_MAX_GEOMETRY_UNIFORM_BLOCKS_EXT, 12}, {GL_MAX_GEOMETRY_TEXTURE_IMAGE_UNITS_EXT, 16}, {GL_MAX_FRAMEBUFFER_LAYERS_EXT, 256}};
    for (unsigned k = 0; k < sizeof known / sizeof known[0]; k++) {
        GLint value = -1;
        glGetIntegerv(known[k].name, &value);
        NO_ERROR();
        if (value < known[k].least) { fprintf(stderr, "ES 3.%d: limit 0x%x is %d\n", minor, known[k].name, value); exit(1); }
    }
}

int main(void) {
    const char *target = getenv("TEZHIP_GL_TARGET");
    const int metal = !target || strcmp(target, "vulkan");
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EXPECT(eglInitialize(display, NULL, NULL) && eglBindAPI(EGL_OPENGL_ES_API));
    const EGLint wanted_config[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    const EGLint surface_attributes[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLConfig config;
    EGLint found = 0;
    EXPECT(eglChooseConfig(display, wanted_config, &config, 1, &found) && found == 1);
    EGLSurface surface = eglCreatePbufferSurface(display, config, surface_attributes);
    for (minor = 1; minor <= 2; minor++) {
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, minor, EGL_NONE};
        EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, attributes);
        EXPECT(context != EGL_NO_CONTEXT);
        EXPECT(eglMakeCurrent(display, surface, surface, context));
        framebuffer_texture = (PFNGLFRAMEBUFFERTEXTUREEXTPROC)eglGetProcAddress("glFramebufferTextureEXT");
        const char *names = (const char *)glGetString(GL_EXTENSIONS);
        EXPECT(names && !strstr(names, "GL_EXT_geometry_shader") == !metal && !strstr(names, "GL_OES_geometry_shader") == !metal);
        if (metal) {
            EXPECT(framebuffer_texture);
            limits();
            orders();
            layers();
            writes();
            separate();
        } else {
            EXPECT(glCreateShader(GL_GEOMETRY_SHADER_EXT) == 0);
            ERROR_IS(GL_INVALID_ENUM);
        }
        NO_ERROR();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
    }
    eglTerminate(display);
    puts(metal ? "geometry stages' inputs, layers, captures and writes match" : "the geometry stage is refused");
    return 0;
}
