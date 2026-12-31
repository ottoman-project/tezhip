#version 450
// tint.frag reading its tint from the push constants push.vert also reads.
layout(set=0, binding=0) uniform sampler2D tile;
layout(push_constant) uniform Push { vec4 scale_offset; vec4 tint; };
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
void main() { color = texture(tile, uv) * tint; }
