#version 450
// transform.vert reading its scale and offset from push constants.
layout(push_constant) uniform Push { vec4 scale_offset; vec4 tint; };
layout(location=0) in vec2 position;
layout(location=0) out vec2 uv;
void main() {
    gl_Position = vec4(position * scale_offset.xy + scale_offset.zw, 0, 1);
    uv = position * 0.5 + 0.5;
}
