#version 450
// tests/vulkan/provoking.c's vertex stage: each vertex's index (gl_VertexIndex, with an indexed draw's vertex offset)
// and instance as a flat id, the instance moving it `shift` in x.
layout(location = 0) in vec2 position;
layout(location = 0) flat out uint id;
layout(push_constant) uniform Push { float shift; } p;
void main() {
    id = uint(gl_VertexIndex) + 1000u * uint(gl_InstanceIndex) + 1u;
    gl_Position = vec4(position.x + p.shift * float(gl_InstanceIndex), position.y, 0.0, 1.0);
}
