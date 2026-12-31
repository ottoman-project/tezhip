#version 300 es
precision mediump float;
precision highp int;
flat in uint v_bits;
flat in ivec3 v_counts;
in vec4 v_color;
layout(location = 0) out vec4 color;
layout(location = 1) out uvec4 bits;
layout(location = 2) out ivec2 counts;
void main() {
    uint high = v_bits >> 16;
    bits = uvec4(v_bits, high, v_bits & 0xffffu, uint(v_counts.x));
    counts = v_counts.yz % ivec2(5, 7);
    ++bits.w;
    bits.z--;
    color = v_color + vec4(lessThan(uvec2(high, 3u), uvec2(4u, high)), equal(v_counts.xy, ivec2(2)));
}
