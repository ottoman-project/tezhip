#version 450
// tests/vulkan/fans.c's fragment stage: the provoking vertex's color.
layout(location = 0) flat in vec4 provoked;
layout(location = 0) out vec4 color;
void main() { color = provoked; }
