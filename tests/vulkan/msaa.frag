#version 450
layout(push_constant) uniform Triangle { vec4 color; vec2 corners[3]; float depth; } triangle;
layout(location = 0) out vec4 color;
void main() { color = triangle.color; }
