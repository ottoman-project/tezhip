#version 450
// tests/vulkan/msaa_int.c: an integer colour.
layout(location = 0) out uvec4 result;
void main() { result = uvec4(10, 20, 30, 40); }
