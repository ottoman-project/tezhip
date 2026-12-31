#version 450
// tests/vulkan/feedback.c: the first draw's color, over the left half.
layout(location = 0) out vec4 color;
void main() { color = vec4(0.5, 0.25, 0.75, 1.0); }
