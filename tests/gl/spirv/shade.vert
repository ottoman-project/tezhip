#version 460 core
// tests/gl/spirv.c's: a triangle over the viewport's part right of `left`, captured by its own decorations.
layout(constant_id = 7) const float left = -1.0;
layout(constant_id = 9) const bool turned = false;
layout(location = 2) in vec4 weights;
layout(location = 0) uniform mat2x4 colors[2];
layout(std140, binding = 3) uniform Bias { vec4 bias; float shares[2]; } bias;
layout(location = 0) out vec4 color;
layout(location = 1) flat out ivec2 whole;
layout(xfb_buffer = 0, xfb_stride = 32, xfb_offset = 0) out gl_PerVertex { vec4 gl_Position; };
layout(location = 3, xfb_buffer = 0, xfb_offset = 16) out vec4 sum;
void main() {
    vec2 at = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 4.0 - 1.0;
    gl_Position = vec4(turned ? at.yx : at, 0.0, 1.0);
    gl_Position.x = max(gl_Position.x, left);
    color = colors[1] * vec2(bias.shares[0], bias.shares[1]) + bias.bias;
    whole = ivec2(3, gl_InstanceID + 5);
    sum = weights * float(gl_VertexID + 1);
}
