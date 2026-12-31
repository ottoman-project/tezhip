#version 310 es
precision highp float;
in vec3 color;
out vec4 result;
void main() { result = vec4(color, 1.0); }
