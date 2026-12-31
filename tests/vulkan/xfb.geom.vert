#version 450
// tests/vulkan/xfb.c's vertex stage before its geometry stage (xfb.geom): its vertex and instance indices, nothing
// captured.
layout(location = 0) in vec4 position;
layout(location = 0) out vec4 ids;
void main() {
    ids = vec4(float(gl_VertexIndex), float(gl_InstanceIndex), 0.0, 0.0);
    gl_Position = vec4(position.xy * 0.01, 0.5, 1.0);
}
