#version 450
// tests/vulkan/layered.c: a square over texels [4, 12) of 16x16 at depth 0.5.
void main() {
    vec2 corners[6] = vec2[](vec2(-0.5, -0.5), vec2(0.5, -0.5), vec2(-0.5, 0.5), vec2(0.5, -0.5), vec2(0.5, 0.5), vec2(-0.5, 0.5));
    gl_Position = vec4(corners[gl_VertexIndex], 0.5, 1.0);
}
