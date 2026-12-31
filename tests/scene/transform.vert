#version 450
// tile.vert scaled and offset by a uniform buffer in material.frag's set.
layout(set=0, binding=2) uniform Transform { vec4 scale_offset; };
layout(location=0) in vec2 position;
layout(location=0) out vec2 uv;
void main() {
    gl_Position = vec4(position * scale_offset.xy + scale_offset.zw, 0, 1);
    uv = position * 0.5 + 0.5;
}
