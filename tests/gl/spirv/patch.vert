#version 460 core
layout(location = 0) out vec3 color;
void main() {
    gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0, 0.0, 1.0);
    color = vec3(gl_VertexID & 1, gl_VertexID >> 1, 0.5);
}
