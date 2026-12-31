#version 450
// tests/vulkan/depth.c's quads: the pushed color.
layout(push_constant) uniform Push { vec4 rect; vec4 color; float depth; } push;
layout(location = 0) out vec4 color;
void main() { color = push.color; }
