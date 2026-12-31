#version 450
// One attribute of KIND (0 float, 1 unsigned, 2 signed), stored by the vertex index past the draw's
// base as four words (vertexPipelineStoresAndAtomics); each vertex a point at the target's centre.
// Compiled three times: glslangValidator -V -DKIND=n.
#if KIND == 0
layout(location = 0) in vec4 fetched;
#define WORDS(v) floatBitsToUint(v)
#elif KIND == 1
layout(location = 0) in uvec4 fetched;
#define WORDS(v) (v)
#else
layout(location = 0) in ivec4 fetched;
#define WORDS(v) uvec4(v)
#endif
layout(set = 0, binding = 0) buffer Results { uvec4 values[]; } results;
layout(push_constant) uniform Draw { uint base; } draw;
void main() {
    results.values[draw.base + uint(gl_VertexIndex)] = WORDS(fetched);
    gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
    gl_PointSize = 1.0;
}
