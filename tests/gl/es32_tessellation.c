// Tezhip's tessellation stages in ES 3.1 contexts (GL_EXT_tessellation_shader) and in ES 3.2 ones: patches
// drawn each way, their winding and domain origin, alone and before a geometry stage; what each domain and spacing makes,
// captured and counted; separate programs; limits, queries and errors. Host Vulkan's contexts are not offered them.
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
static PFNGLPATCHPARAMETERIEXTPROC patch_parameter;
#define ENTRY(type, name) type name = (type)eglGetProcAddress(#name); EXPECT(name)

static const char *shader_text(const char *text) {
    static char made[5][8192];
    static int next;
    char *out = made[next = (next + 1) % 5];
    snprintf(out, sizeof made[0], "#version 3%d0 es\n%sprecision highp float;\nprecision highp int;\n%s", minor,
        minor == 2 ? "" : "#extension GL_EXT_tessellation_shader : require\n#extension GL_EXT_geometry_shader : require\n", text);
    return out;
}

// A program of the sources given (vertex, control, evaluation, geometry, fragment; NULL for none), linked or, with `refused`, not.
static GLuint linked(const char *const texts[5], const char *capture, int separable, int refused) {
    const GLenum stages[] = {GL_VERTEX_SHADER, GL_TESS_CONTROL_SHADER_EXT, GL_TESS_EVALUATION_SHADER_EXT, GL_GEOMETRY_SHADER_EXT, GL_FRAGMENT_SHADER};
    GLuint program = glCreateProgram();
    char log[4096];
    GLint good = 0, type = 0;
    if (separable) { ENTRY(PFNGLPROGRAMPARAMETERIPROC, glProgramParameteri); glProgramParameteri(program, GL_PROGRAM_SEPARABLE, GL_TRUE); }
    if (capture) glTransformFeedbackVaryings(program, 1, &capture, GL_INTERLEAVED_ATTRIBS);
    for (int k = 0; k < 5; k++) {
        if (!texts[k]) continue;
        const char *text = shader_text(texts[k]);
        GLuint shader = glCreateShader(stages[k]);
        glShaderSource(shader, 1, &text, NULL);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_SHADER_TYPE, &type);
        EXPECT((GLenum)type == stages[k]);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
        if (!good) { glGetShaderInfoLog(shader, sizeof log, NULL, log); fprintf(stderr, "compile failed:\n%s\n%s\n", log, text); exit(1); }
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &good);
    if (!good && !refused) { glGetProgramInfoLog(program, sizeof log, NULL, log); fprintf(stderr, "link failed:\n%s\n", log); exit(1); }
    EXPECT((good == 0) == refused);
    NO_ERROR();
    return program;
}

static GLuint buffer_of(GLenum target, const void *bytes, GLsizeiptr size) {
    GLuint made;
    glGenBuffers(1, &made);
    glBindBuffer(target, made);
    glBufferData(target, size, bytes, GL_DYNAMIC_COPY);
    return made;
}

// Patches of 4 corners, a cell each of a row of two (a patch a gl_PrimitiveID): corners by number, so no attributes.
static const char *cell_vertex = "flat out int id;\nvoid main() { id = gl_VertexID; gl_Position = vec4(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1), 0.0, 1.0); }\n";
static const char *cell_control = "layout(vertices = 4) out;\nflat in int id[];\nflat out int ids[];\npatch out vec2 share;\nuniform float level;\n"
    "void main() {\n    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position + vec4(float(gl_PrimitiveID), 0.0, 0.0, 0.0);\n"
    "    ids[gl_InvocationID] = id[gl_InvocationID];\n    barrier();\n"
    "    share = vec2(float(ids[0] / 4), float(gl_PatchVerticesIn) / 8.0);\n"
    "    for (int k = 0; k < 4; k++) gl_TessLevelOuter[k] = level;\n    gl_TessLevelInner[0] = level;\n    gl_TessLevelInner[1] = level;\n}\n";
static const char *share_fragment = "in vec3 seen;\nlayout(location = 0) out vec4 color;\nvoid main() { color = vec4(seen, 1.0); }\n";

static GLuint target_of(int width, int height, GLuint *fb) {
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
    glGenFramebuffers(1, fb);
    glBindFramebuffer(GL_FRAMEBUFFER, *fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glViewport(0, 0, width, height);
    glClearColor(0, 0, 0, 0);
    return texture;
}

// Two quads side by side fill a 16x8 target, drawn each way; the winding GL's `order` and front face give decides what culling
// keeps; gl_TessCoord starts at the lower left.
static void drawn(void) {
    ENTRY(PFNGLDRAWARRAYSINDIRECTPROC, glDrawArraysIndirect);
    ENTRY(PFNGLDRAWELEMENTSINDIRECTPROC, glDrawElementsIndirect);
    GLuint fb, texture = target_of(16, 8, &fb), array, index, args;
    // 0xffff restarts nothing in patches: no such index here, but the state is on.
    const uint16_t indices[] = {0, 1, 2, 3, 4, 5, 6, 7};
    const uint32_t direct[5] = {8, 1, 0, 0, 0};
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    index = buffer_of(GL_ELEMENT_ARRAY_BUFFER, indices, sizeof indices);
    args = buffer_of(GL_DRAW_INDIRECT_BUFFER, direct, sizeof direct);
    for (int variant = 0; variant < 8; variant++) {
        const int triangles = variant & 1, clockwise = variant >> 1 & 1, geometry = variant >> 2;
        char evaluation[1024];
        snprintf(evaluation, sizeof evaluation, "layout(%s, %s) in;\npatch in vec2 share;\nout vec3 %s;\nvoid main() {\n    vec2 at = gl_TessCoord.xy%s;\n"
            "    vec4 p = mix(mix(gl_in[0].gl_Position, gl_in[1].gl_Position, at.x), mix(gl_in[2].gl_Position, gl_in[3].gl_Position, at.x), at.y);\n"
            "    %s = vec3(share.x, share.y, at.y);\n    gl_Position = vec4(p.x - 1.0, p.y * 2.0 - 1.0, 0.0, 1.0);\n}\n",
            triangles ? "triangles" : "quads", clockwise ? "cw" : "ccw", geometry ? "given" : "seen", triangles ? " * 2.0" : "", geometry ? "given" : "seen");
        const char *pass = "layout(triangles) in;\nlayout(triangle_strip, max_vertices = 3) out;\nin vec3 given[];\nout vec3 seen;\n"
            "void main() { for (int k = 0; k < 3; k++) { seen = given[k]; gl_Position = gl_in[k].gl_Position; EmitVertex(); } }\n";
        const char *texts[5] = {cell_vertex, cell_control, evaluation, geometry ? pass : NULL, share_fragment};
        GLuint program = linked(texts, NULL, 0, 0);
        GLint value = 0;
        glGetProgramiv(program, GL_TESS_CONTROL_OUTPUT_VERTICES_EXT, &value);
        EXPECT(value == 4);
        glGetProgramiv(program, GL_TESS_GEN_MODE_EXT, &value);
        EXPECT(value == (triangles ? GL_TRIANGLES : GL_QUADS_EXT));
        glGetProgramiv(program, GL_TESS_GEN_VERTEX_ORDER_EXT, &value);
        EXPECT(value == (clockwise ? GL_CW : GL_CCW));
        glGetProgramiv(program, GL_TESS_GEN_SPACING_EXT, &value);
        EXPECT(value == GL_EQUAL);
        glUseProgram(program);
        glUniform1f(glGetUniformLocation(program, "level"), 3.0f);
        patch_parameter(GL_PATCH_VERTICES_EXT, 4);
        for (int way = 0; way < 6; way++) {
            // 0-3: a draw each way; 4, 5: culling the back faces, front faces clockwise in 5.
            glClear(GL_COLOR_BUFFER_BIT);
            if (way >= 4) { glEnable(GL_CULL_FACE); glFrontFace(way == 5 ? GL_CW : GL_CCW); }
            glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
            if (way == 1) glDrawElements(GL_PATCHES_EXT, 8, GL_UNSIGNED_SHORT, NULL);
            else if (way == 2) glDrawArraysIndirect(GL_PATCHES_EXT, NULL);
            else if (way == 3) glDrawElementsIndirect(GL_PATCHES_EXT, GL_UNSIGNED_SHORT, NULL);
            else glDrawArrays(GL_PATCHES_EXT, 0, way == 0 ? 11 : 8);
            glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
            glDisable(GL_CULL_FACE);
            glFrontFace(GL_CCW);
            NO_ERROR();
            uint8_t pixels[8][16][4];
            glReadPixels(0, 0, 16, 8, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            const int kept = way < 4 || clockwise == (way == 5);
            for (int y = 0; y < 8; y++) for (int x = 0; x < 16; x++) {
                // The triangle domain, doubled, covers the lower left of each cell and (its hypotenuse) past the rest.
                const uint8_t *p = pixels[y][x];
                const int red = x / 8 * 255, blue = (2 * y + 1) * 255 / 16;
                if (kept ? p[3] != 255 || (!triangles && (p[0] != red || p[1] != 128)) || abs(p[2] - blue) > 2 : p[3] != 0) {
                    fprintf(stderr, "ES 3.%d: variant %d way %d: pixel %d,%d is %d %d %d %d, expected %d 128 %d %s\n", minor, variant, way, x, y, p[0], p[1], p[2], p[3],
                        red, blue, kept ? "drawn" : "culled");
                    exit(1);
                }
            }
        }
        // Patches alone are drawn, and by tessellation programs alone.
        glDrawArrays(GL_TRIANGLES, 0, 3);
        ERROR_IS(GL_INVALID_OPERATION);
        glDeleteProgram(program);
    }
    const char *plain[5] = {"void main() { gl_Position = vec4(0.0); }\n", NULL, NULL, NULL, "void main() {}\n"};
    GLuint program = linked(plain, NULL, 0, 0);
    GLint value;
    glUseProgram(program);
    glDrawArrays(GL_PATCHES_EXT, 0, 4);
    ERROR_IS(GL_INVALID_OPERATION);
    glGetProgramiv(program, GL_TESS_GEN_MODE_EXT, &value);
    ERROR_IS(GL_INVALID_OPERATION);
    glDeleteProgram(program);
    const char *half[5] = {cell_vertex, cell_control, NULL, NULL, "void main() {}\n"};
    glDeleteProgram(linked(half, NULL, 0, 1));
    glUseProgram(0);
    glDeleteBuffers(1, &index);
    glDeleteBuffers(1, &args);
    glDeleteVertexArrays(1, &array);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(1, &texture);
    NO_ERROR();
}

// What tessellation makes, captured and counted: a domain, its spacing and level against the primitives GL's rules give and the
// range its coordinates fill, for patch sizes the control stage does not share.
static void captured(void) {
    const struct { const char *layout; float level; GLenum mode; int primitives; } cases[] = {
        {"triangles", 1, GL_TRIANGLES, 1}, {"quads", 1, GL_TRIANGLES, 2}, {"quads", 4, GL_TRIANGLES, 32}, {"triangles", 3, GL_TRIANGLES, 13},
        {"isolines", 4, GL_LINES, 16}, {"quads, point_mode", 2, GL_POINTS, 9}, {"triangles, point_mode", 2, GL_POINTS, 7},
        {"quads, fractional_even_spacing", 1, GL_TRIANGLES, 8}, {"quads, fractional_odd_spacing", 2.5f, GL_TRIANGLES, 18}, {"quads", 0, GL_TRIANGLES, 0}};
    static const float blank[4096];
    GLuint array;
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) for (int size = 1; size <= 32; size += 31) {
        const int corners = cases[k].mode == GL_TRIANGLES ? 3 : cases[k].mode == GL_LINES ? 2 : 1;
        char evaluation[1024];
        snprintf(evaluation, sizeof evaluation, "layout(%s) in;\nflat in int ids[];\nout vec4 made;\n"
            "void main() { made = vec4(gl_TessCoord.xy, float(gl_PrimitiveID), float(gl_PatchVerticesIn * 1000 + ids[1])); gl_Position = vec4(gl_TessCoord, 1.0); }\n", cases[k].layout);
        const char *texts[5] = {"flat out int id;\nvoid main() { id = gl_VertexID; gl_Position = vec4(0.0); }\n",
            "layout(vertices = 2) out;\nflat in int id[];\nflat out int ids[];\nuniform float level;\n"
            "void main() {\n    ids[gl_InvocationID] = id[gl_in.length() * 0 + gl_PatchVerticesIn - 1] + gl_InvocationID;\n"
            "    gl_TessLevelOuter[0] = level; gl_TessLevelOuter[1] = level; gl_TessLevelOuter[2] = level; gl_TessLevelOuter[3] = level;\n"
            "    gl_TessLevelInner[0] = level; gl_TessLevelInner[1] = level;\n}\n", evaluation, NULL, "void main() {}\n"};
        GLuint program = linked(texts, "made", 0, 0), out = buffer_of(GL_TRANSFORM_FEEDBACK_BUFFER, blank, sizeof blank), queries[2], counts[2] = {0};
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, out);
        glUseProgram(program);
        glUniform1f(glGetUniformLocation(program, "level"), cases[k].level);
        patch_parameter(GL_PATCH_VERTICES_EXT, size);
        glGenQueries(2, queries);
        glEnable(GL_RASTERIZER_DISCARD);
        glBeginQuery(GL_PRIMITIVES_GENERATED_EXT, queries[0]);
        glBeginQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN, queries[1]);
        glBeginTransformFeedback(cases[k].mode);
        glDrawArrays(GL_PATCHES_EXT, 0, 2 * size);
        glEndTransformFeedback();
        // Counted alone, without a capture.
        glDrawArrays(GL_PATCHES_EXT, 0, size);
        glEndQuery(GL_PRIMITIVES_GENERATED_EXT);
        glEndQuery(GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN);
        glDisable(GL_RASTERIZER_DISCARD);
        NO_ERROR();
        for (int q = 0; q < 2; q++) glGetQueryObjectuiv(queries[q], GL_QUERY_RESULT, &counts[q]);
        if ((int)counts[0] != 3 * cases[k].primitives || (int)counts[1] != 2 * cases[k].primitives) {
            fprintf(stderr, "ES 3.%d: %s at level %g, patches of %d: %u generated and %u written, expected %d and %d\n", minor, cases[k].layout, cases[k].level, size,
                counts[0], counts[1], 3 * cases[k].primitives, 2 * cases[k].primitives);
            exit(1);
        }
        const float (*seen)[4] = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof blank, GL_MAP_READ_BIT);
        EXPECT(seen);
        const int vertices = 2 * cases[k].primitives * corners;
        int patches[2] = {0};
        for (int v = 0; v < vertices; v++) {
            const int patch = (int)seen[v][2];
            EXPECT(patch == 0 || patch == 1);
            patches[patch]++;
            EXPECT(seen[v][0] >= 0 && seen[v][0] <= 1 && seen[v][1] >= 0 && seen[v][1] <= 1);
            // The evaluation stage's patch is the control stage's output; the control stage's, the draw's.
            if (seen[v][3] != 2000 + patch * size + size) { fprintf(stderr, "ES 3.%d: %s: vertex %d of patches of %d has %g\n", minor, cases[k].layout, v, size, seen[v][3]); exit(1); }
        }
        EXPECT(patches[0] == patches[1]);
        glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER);
        glDeleteQueries(2, queries);
        glDeleteBuffers(1, &out);
        glUseProgram(0);
        glDeleteProgram(program);
        NO_ERROR();
    }
    glDeleteVertexArrays(1, &array);
}

// Each stage a program of its own; a pipeline with one tessellation stage of the two draws nothing but an error.
static void separate(void) {
    ENTRY(PFNGLGENPROGRAMPIPELINESPROC, glGenProgramPipelines);
    ENTRY(PFNGLBINDPROGRAMPIPELINEPROC, glBindProgramPipeline);
    ENTRY(PFNGLUSEPROGRAMSTAGESPROC, glUseProgramStages);
    ENTRY(PFNGLDELETEPROGRAMPIPELINESPROC, glDeleteProgramPipelines);
    ENTRY(PFNGLPROGRAMUNIFORM1FPROC, glProgramUniform1f);
    ENTRY(PFNGLGETPROGRAMRESOURCEIVPROC, glGetProgramResourceiv);
    ENTRY(PFNGLGETPROGRAMRESOURCEINDEXPROC, glGetProgramResourceIndex);
#define BLOCK "gl_PerVertex { vec4 gl_Position; }"
    const char *parts[5][5] = {{"layout(location = 0) out float share;\nout " BLOCK ";\nvoid main() { share = 0.25; gl_Position = vec4(float(gl_VertexID & 1) * 2.0 - 1.0, float(gl_VertexID >> 1) * 2.0 - 1.0, 0.0, 1.0); }\n"},
        {NULL, "layout(vertices = 4) out;\nin " BLOCK " gl_in[];\nout " BLOCK " gl_out[];\nlayout(location = 0) in float share[];\nlayout(location = 0) out float mine[];\n"
            "layout(location = 3) patch out float whole;\nuniform float level;\n"
            "void main() { gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position; mine[gl_InvocationID] = share[gl_InvocationID]; whole = 0.75;\n"
            "for (int k = 0; k < 4; k++) gl_TessLevelOuter[k] = level;\ngl_TessLevelInner[0] = level; gl_TessLevelInner[1] = level; }\n"},
        {NULL, NULL, "layout(quads) in;\nin " BLOCK " gl_in[];\nout " BLOCK ";\nlayout(location = 0) in float mine[];\nlayout(location = 3) patch in float whole;\nlayout(location = 0) out vec2 made;\n"
            "void main() { made = vec2(mine[2], whole); gl_Position = mix(mix(gl_in[0].gl_Position, gl_in[1].gl_Position, gl_TessCoord.x), mix(gl_in[2].gl_Position, gl_in[3].gl_Position, gl_TessCoord.x), gl_TessCoord.y); }\n"},
        {NULL}, {NULL, NULL, NULL, NULL, "layout(location = 0) in vec2 made;\nlayout(location = 0) out vec4 color;\nvoid main() { color = vec4(made, 0.0, 1.0); }\n"}};
    const GLbitfield bits[5] = {GL_VERTEX_SHADER_BIT, GL_TESS_CONTROL_SHADER_BIT_EXT, GL_TESS_EVALUATION_SHADER_BIT_EXT, 0, GL_FRAGMENT_SHADER_BIT};
    GLuint programs[5] = {0}, pipeline, array, fb, texture = target_of(4, 4, &fb);
    glGenVertexArrays(1, &array);
    glBindVertexArray(array);
    glUseProgram(0);
    glGenProgramPipelines(1, &pipeline);
    glBindProgramPipeline(pipeline);
    for (int k = 0; k < 5; k++) if (k != 3) programs[k] = linked(parts[k], NULL, 1, 0);
    // The control program's outputs: one a vertex, one a patch.
    const GLenum per_patch = GL_IS_PER_PATCH_EXT, by_control = GL_REFERENCED_BY_TESS_CONTROL_SHADER_EXT;
    GLint value = -1;
    glGetProgramResourceiv(programs[1], GL_PROGRAM_OUTPUT, glGetProgramResourceIndex(programs[1], GL_PROGRAM_OUTPUT, "whole"), 1, &per_patch, 1, NULL, &value);
    EXPECT(value == 1);
    glGetProgramResourceiv(programs[1], GL_PROGRAM_OUTPUT, glGetProgramResourceIndex(programs[1], GL_PROGRAM_OUTPUT, "mine"), 1, &per_patch, 1, NULL, &value);
    EXPECT(value == 0);
    glGetProgramResourceiv(programs[1], GL_UNIFORM, glGetProgramResourceIndex(programs[1], GL_UNIFORM, "level"), 1, &by_control, 1, NULL, &value);
    EXPECT(value == 1);
    NO_ERROR();
    for (int k = 0; k < 5; k++) if (k != 2 && k != 3) glUseProgramStages(pipeline, bits[k], programs[k]);
    patch_parameter(GL_PATCH_VERTICES_EXT, 4);
    glDrawArrays(GL_PATCHES_EXT, 0, 4);
    ERROR_IS(GL_INVALID_OPERATION);
    glUseProgramStages(pipeline, bits[2], programs[2]);
    // The control program's uniform reaches the pipeline's draws, changed between them.
    for (int level = 0; level < 3; level++) {
        glProgramUniform1f(programs[1], glGetUniformLocation(programs[1], "level"), (float)level);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_PATCHES_EXT, 0, 4);
        NO_ERROR();
        uint8_t pixels[16][4];
        glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        for (int k = 0; k < 16; k++) EXPECT(level ? pixels[k][0] == 64 && pixels[k][1] == 191 && pixels[k][3] == 255 : pixels[k][3] == 0);
    }
    glDrawArrays(GL_TRIANGLES, 0, 3);
    ERROR_IS(GL_INVALID_OPERATION);
    glBindProgramPipeline(0);
    glDeleteProgramPipelines(1, &pipeline);
    for (int k = 0; k < 5; k++) glDeleteProgram(programs[k]);
    glDeleteVertexArrays(1, &array);
    glDeleteFramebuffers(1, &fb);
    glDeleteTextures(1, &texture);
    NO_ERROR();
}

static void limits(void) {
    ENTRY(PFNGLPRIMITIVEBOUNDINGBOXEXTPROC, glPrimitiveBoundingBoxEXT);
    const struct { GLenum name; GLint least; } known[] = {{GL_MAX_PATCH_VERTICES_EXT, 32}, {GL_MAX_TESS_GEN_LEVEL_EXT, 64}, {GL_MAX_TESS_CONTROL_UNIFORM_COMPONENTS_EXT, 1024},
        {GL_MAX_TESS_CONTROL_TEXTURE_IMAGE_UNITS_EXT, 16}, {GL_MAX_TESS_CONTROL_OUTPUT_COMPONENTS_EXT, 64}, {GL_MAX_TESS_PATCH_COMPONENTS_EXT, 120},
        {GL_MAX_TESS_CONTROL_TOTAL_OUTPUT_COMPONENTS_EXT, 2048}, {GL_MAX_TESS_EVALUATION_OUTPUT_COMPONENTS_EXT, 64}, {GL_MAX_TESS_EVALUATION_UNIFORM_BLOCKS_EXT, 12},
        {GL_MAX_COMBINED_UNIFORM_BLOCKS, 70}, {GL_MAX_UNIFORM_BUFFER_BINDINGS, 72}, {GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, 96}};
    for (unsigned k = 0; k < sizeof known / sizeof known[0]; k++) {
        GLint value = -1;
        glGetIntegerv(known[k].name, &value);
        NO_ERROR();
        if (value < known[k].least) { fprintf(stderr, "ES 3.%d: limit 0x%x is %d\n", minor, known[k].name, value); exit(1); }
    }
    GLint size = 0;
    glGetIntegerv(GL_PATCH_VERTICES_EXT, &size);
    EXPECT(size == 3);
    patch_parameter(GL_PATCH_VERTICES_EXT, 0);
    ERROR_IS(GL_INVALID_VALUE);
    patch_parameter(GL_PATCH_VERTICES_EXT, 33);
    ERROR_IS(GL_INVALID_VALUE);
    patch_parameter(GL_PATCHES_EXT, 3);
    ERROR_IS(GL_INVALID_ENUM);
    GLfloat box[8] = {0};
    glGetFloatv(GL_PRIMITIVE_BOUNDING_BOX_EXT, box);
    for (int k = 0; k < 8; k++) EXPECT(box[k] == (k < 3 ? -1.0f : 1.0f));
    glPrimitiveBoundingBoxEXT(1, 2, 3, 4, 5, 6, 7, 8);
    glGetFloatv(GL_PRIMITIVE_BOUNDING_BOX_EXT, box);
    for (int k = 0; k < 8; k++) EXPECT(box[k] == (float)(k + 1));
    GLboolean restarts = GL_TRUE;
    glGetBooleanv(GL_PRIMITIVE_RESTART_FOR_PATCHES_SUPPORTED, &restarts);
    EXPECT(!restarts);
    NO_ERROR();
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
        patch_parameter = (PFNGLPATCHPARAMETERIEXTPROC)eglGetProcAddress("glPatchParameteriEXT");
        const char *names = (const char *)glGetString(GL_EXTENSIONS);
        EXPECT(names && !strstr(names, "GL_EXT_tessellation_shader") == !metal && !strstr(names, "GL_OES_tessellation_shader") == !metal);
        if (metal) {
            EXPECT(patch_parameter);
            limits();
            drawn();
            captured();
            separate();
        } else {
            EXPECT(glCreateShader(GL_TESS_CONTROL_SHADER_EXT) == 0);
            ERROR_IS(GL_INVALID_ENUM);
        }
        NO_ERROR();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
    }
    eglTerminate(display);
    puts(metal ? "tessellated patches, captures, separate programs and queries match" : "the tessellation stages are refused");
    return 0;
}
