#version 450
#extension GL_ARB_gpu_shader_int64 : require
// 64-bit integer varyings (flat), each component's high word set so a lost or swapped word shows:
// a scalar at 0, an i64vec2 at 1, a u64vec3 across 2 and 3, and a block at 4 of an i64vec4 across
// 4 and 5 then a vec2 at 6 (its own Location: the Khronos validation layer, 1.4.341, counts the
// i64vec4 member as one location, where Vulkan's location assignment gives it two). Only the
// provoking vertex's (vertex 0's) values reach the fragment stage (blocks_wide.frag), which
// recovers (1, 101, 6, 7) from them.
const int64_t high = int64_t(1) << 40;
layout(location = 0) flat out int64_t a;
layout(location = 1) flat out i64vec2 b;
layout(location = 2) flat out u64vec3 c;
layout(location = 4) out Block { flat i64vec4 d; layout(location = 6) vec2 e; } block;
void main() {
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    int64_t vertex = int64_t(gl_VertexIndex);
    a = high + 1 + 1000 * vertex;
    b = i64vec2(-high + 50 + 10 * vertex, high);
    c = u64vec3(uint64_t(3 * high + 50), uint64_t(3 * high), uint64_t(high) * uint64_t(1 + vertex));
    block.d = i64vec4(high, -high, 2 * high + 6, -2 * high);
    block.e = vec2(5.0, 7.0);
}
