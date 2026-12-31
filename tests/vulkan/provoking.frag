#version 450
// tests/vulkan/provoking.c's fragment stage: the provoking vertex's id.
layout(location = 0) flat in uint id;
layout(location = 0) out uint color;
void main() { color = id; }
