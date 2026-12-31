#version 450
// tests/vulkan/raster_dynamic.c's fragment stage: the push constant's color.
layout(push_constant) uniform Push { vec4 color; } p;
layout(location = 0) out vec4 color;
void main() { color = p.color; }
