#version 320 es
precision mediump float;
in vec2 seen;
out vec4 result;
void main() { result = vec4(seen, 0.0, 1.0); }
