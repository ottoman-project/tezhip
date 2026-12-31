#version 450
// tests/vulkan/blend_dynamic.c's fragment stage: the push constant's color.
layout(push_constant) uniform Push { float x0; float pad0; float pad1; float pad2; vec4 color; } p;
layout(location = 0) out vec4 color;
void main() { color = p.color; }
