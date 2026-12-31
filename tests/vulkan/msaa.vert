#version 450
// A triangle whose corners, depth and color are push constants.
layout(push_constant) uniform Triangle { vec4 color; vec2 corners[3]; float depth; } triangle;
void main() { gl_Position = vec4(triangle.corners[gl_VertexIndex], triangle.depth, 1.0); }
