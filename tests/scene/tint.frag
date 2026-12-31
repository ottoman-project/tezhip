#version 450
layout(set=0, binding=0) uniform sampler2D tile;
layout(set=1, binding=0) uniform Material { vec4 reserved; vec4 tint; };
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
void main() { color = texture(tile, uv) * tint; }
