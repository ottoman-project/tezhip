#version 450
// tests/vulkan/robust.c: the point's value.
layout(location = 0) flat in uint carried;
layout(location = 0) out uint result;
void main() { result = carried; }
