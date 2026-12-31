#version 450
#extension GL_EXT_nonuniform_qualifier : require
// Descriptor indexing (tests/vulkan/indexing.c): pixel i of an 8x5 target reads image 25i of a
// runtime array of textures through sampler i % 4, with non-uniform indices.
layout(set = 0, binding = 0) uniform texture2D images[];
layout(set = 0, binding = 1) uniform sampler samplers[4];
layout(location = 0) out vec4 color;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    int i = p.y * 8 + p.x;
    color = texture(sampler2D(images[nonuniformEXT(25 * i)], samplers[nonuniformEXT(i % 4)]), vec2(0.5));
}
