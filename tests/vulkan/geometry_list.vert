#version 450
// A triangle covering the target, from the vertex index alone.
layout(location = 0) out vec4 shade;
void main() {
    vec2 corners[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    gl_Position = vec4(corners[gl_VertexIndex % 3], 0.0, 1.0);
    shade = vec4(float(gl_VertexIndex), float(gl_InstanceIndex), 0.0, 1.0);
}
