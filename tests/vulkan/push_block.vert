#version 450
// tests/vulkan/push_block.c: a triangle past the target's edges, shifted by word 40 of the push
// block (2.0, which it takes back: a missing word would move it).
layout(push_constant) uniform Block { uint words[64]; } block;
void main() {
    const vec2 corners[3] = vec2[](vec2(-1, -1), vec2(3, -1), vec2(-1, 3));
    vec2 at = corners[gl_VertexIndex];
    at.x += uintBitsToFloat(block.words[40]) - 2.0;
    gl_Position = vec4(at, 0.0, 1.0);
}
