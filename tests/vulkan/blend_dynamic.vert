#version 450
// tests/vulkan/blend_dynamic.c's vertex stage: a quad covering the strip of columns [x0, x0 + 0.5) in
// normalized coordinates (the push constant's first word), the full height.
layout(push_constant) uniform Push { float x0; float pad0; float pad1; float pad2; vec4 color; } p;
void main() {
    const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 0), vec2(1, 1), vec2(0, 1));
    vec2 c = corners[gl_VertexIndex];
    gl_Position = vec4(p.x0 + 0.5 * c.x, 2.0 * c.y - 1.0, 0.0, 1.0);
}
