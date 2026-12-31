#version 450
// tests/vulkan/clip_control.c's fragment stage: green.
layout(location = 0) out vec4 color;
void main() { color = vec4(0.0, 1.0, 0.0, 1.0); }
