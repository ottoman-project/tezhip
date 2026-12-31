#version 150
in float v_shade;
out vec4 color;
void main() { color = vec4(vec3(v_shade), 1.0); }
