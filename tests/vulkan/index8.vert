#version 450
// tests/vulkan/index8.c's vertex stage: a corner of a cell at its position, in its cell's color.
layout(location = 0) in vec2 position;
layout(location = 1) in vec4 color;
layout(location = 0) out vec4 shade;
void main() {
    gl_Position = vec4(position, 0.0, 1.0);
    shade = color;
}
