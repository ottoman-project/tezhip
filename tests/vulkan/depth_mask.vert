#version 450
// tests/vulkan/depth_mask.c: a triangle from its positions, at the depth the push constant gives.
layout(location = 0) in vec2 position;
layout(push_constant) uniform Depth { float z; } depth;
void main() { gl_Position = vec4(position, depth.z, 1.0); }
