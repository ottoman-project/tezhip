#version 450
// tint.frag with the material's uniforms and texture in one descriptor set.
layout(set=0, binding=0) uniform Material { vec4 reserved; vec4 tint; };
layout(set=0, binding=1) uniform sampler2D tile;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
void main() { color = texture(tile, uv) * tint; }
