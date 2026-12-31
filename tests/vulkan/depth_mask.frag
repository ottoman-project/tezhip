#version 450
// tests/vulkan/depth_mask.c: red.
layout(location = 0) out vec4 color;
void main() { color = vec4(1.0, 0.0, 0.0, 1.0); }
