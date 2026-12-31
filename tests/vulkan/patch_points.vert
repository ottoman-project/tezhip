#version 450
// tests/vulkan/patch_points.c's vertex stage: each control point's position, in clip coordinates.
layout(location = 0) in vec2 position;
void main() { gl_Position = vec4(position, 0.5, 1.0); }
