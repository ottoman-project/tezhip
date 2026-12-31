#version 450
// tests/vulkan/vertex_input.c's fragment stage: the vertex stage's shade.
layout(location = 0) flat in vec4 shade;
layout(location = 0) out vec4 color;
void main() { color = shade; }
