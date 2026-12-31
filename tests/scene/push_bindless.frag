#version 450
#extension GL_EXT_nonuniform_qualifier : require
// push.frag reading its tile from a runtime array of textures (descriptor indexing), at the
// index each draw pushes after its tint (tests/scene/vulkan.c, the bindless scene).
layout(set=0, binding=0) uniform texture2D textures[];
layout(set=0, binding=1) uniform sampler tile_sampler;
layout(push_constant) uniform Push { vec4 scale_offset; vec4 tint; uint texture_index; };
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
void main() { color = texture(sampler2D(textures[texture_index], tile_sampler), uv) * tint; }
