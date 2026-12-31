#version 450
// A vertex at its position, at the pushed depth.
layout(location = 0) in vec2 position;
layout(push_constant) uniform Draw { vec4 color; float depth; } draw;
void main() { gl_Position = vec4(position, draw.depth, 1.0); }
