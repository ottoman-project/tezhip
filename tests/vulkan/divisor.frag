#version 450
// tests/vulkan/divisor.c: the attributes the instance read, as they are.
layout(location = 0) flat in uvec4 values;
layout(location = 0) out uvec4 color;
void main() { color = values; }
