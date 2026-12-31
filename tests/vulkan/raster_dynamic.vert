#version 450
// tests/vulkan/raster_dynamic.c's vertex stage: each vertex's position, already in clip coordinates.
layout(location = 0) in vec3 position;
void main() { gl_Position = vec4(position, 1.0); }
