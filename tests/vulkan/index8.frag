#version 450
// tests/vulkan/index8.c's fragment stage: the cell's color.
layout(location = 0) in vec4 shade;
layout(location = 0) out vec4 color;
void main() { color = shade; }
