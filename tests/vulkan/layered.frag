#version 450
// tests/vulkan/layered.c: green.
layout(location = 0) out vec4 result;
void main() { result = vec4(0.0, 1.0, 0.0, 1.0); }
