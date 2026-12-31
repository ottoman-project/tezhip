#version 450
// tests/vulkan/large_points.c's fragment stage: the fragment's point coordinate in red and green.
layout(location = 0) out vec4 color;
void main() { color = vec4(gl_PointCoord, 0.0, 1.0); }
