#version 450
// tests/vulkan/indirect.c: a quad in cell (vertex group + gl_InstanceIndex) of a 4x4 grid
// of 8x8 cells on a 32x32 target, inset by a texel on each side. Indexed draws (`indexed`
// set) name corner v % 4 of group v / 4 by index; plain draws take six vertices per quad.
layout(push_constant) uniform Push { uint indexed; } push;
layout(location = 0) flat out uint cell;
void main() {
    uint v = uint(gl_VertexIndex);
    uint k = v % 6u;
    uint corner = push.indexed != 0u ? v % 4u : (k < 3u ? k : (k == 5u ? 3u : 5u - k));
    uint group = push.indexed != 0u ? v / 4u : v / 6u;
    cell = group + uint(gl_InstanceIndex);
    vec2 at = vec2(float(cell % 4u), float(cell / 4u)) * 8.0 + 1.0 + vec2(float(corner & 1u), float(corner >> 1u)) * 6.0;
    gl_Position = vec4(at / 16.0 - 1.0, 0.0, 1.0);
}
