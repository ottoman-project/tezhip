#version 450
// tests/vulkan/tess_origin.c's vertex stage: control point gl_VertexIndex of a quad covering the
// columns from the push constant's x0 half a target wide, the full height, corners in the order
// (0, 0), (1, 0), (1, 1), (0, 1) of that box.
layout(push_constant) uniform Push { float x0; } p;
void main() {
    const vec2 corners[4] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(0, 1));
    vec2 c = corners[gl_VertexIndex];
    gl_Position = vec4(p.x0 + c.x, 2.0 * c.y - 1.0, 0.5, 1.0);
}
