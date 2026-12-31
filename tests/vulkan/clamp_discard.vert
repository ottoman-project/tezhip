#version 450
// tests/vulkan/clamp_discard.c's vertex stage: a triangle covering the target at depth 1.5, beyond
// the far plane, which depth clamping keeps.
void main() {
    const vec2 corners[3] = vec2[](vec2(-1, -1), vec2(3, -1), vec2(-1, 3));
    gl_Position = vec4(corners[gl_VertexIndex], 1.5, 1.0);
}
