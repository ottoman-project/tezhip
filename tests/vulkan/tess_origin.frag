#version 450
// tests/vulkan/tess_origin.c's fragment stage: red.
layout(location = 0) out vec4 color;
void main() { color = vec4(1.0, 0.0, 0.0, 1.0); }
