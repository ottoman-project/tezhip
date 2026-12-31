#version 450
// tests/vulkan/xfb.c's vertex stage: its position and a value captured to buffer 0 (32 bytes a record), and its vertex
// and instance indices as floats to buffer 1 (8 bytes a record).
layout(location = 0) in vec4 position;
layout(location = 0, xfb_buffer = 0, xfb_offset = 16, xfb_stride = 32) out vec4 value;
layout(location = 1, xfb_buffer = 1, xfb_offset = 0, xfb_stride = 8) out vec2 ids;
layout(xfb_buffer = 0, xfb_offset = 0) out gl_PerVertex { vec4 gl_Position; };
void main() {
    value = position * 2.0 + vec4(float(gl_VertexIndex));
    ids = vec2(float(gl_VertexIndex), float(gl_InstanceIndex));
    gl_Position = vec4(position.xy * 0.01, 0.5, 1.0);
}
