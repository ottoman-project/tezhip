#version 300 es
// GLSL ES 3.00's integers: uint arithmetic, shifts of either signedness, bit operators, %, conversions both
// ways, compound assignments, and switch (fallthrough, default, a break in a loop's switch, a continue past it).
layout(location = 0) in vec4 position;
layout(location = 1) in uvec2 ids;
layout(location = 2) in ivec2 offsets;
uniform uint mask;
uniform int shift;
flat out uint v_bits;
flat out ivec3 v_counts;
out vec4 v_color;
void main() {
    uint a = ids.x * 3u + (ids.y >> 2) - (ids.x % 7u);
    int b = offsets.x << shift;
    b >>= 1;
    b = (b & 0xff) | (offsets.y ^ -1);
    a ^= mask;
    a <<= uint(shift);
    a = ~a / 3u;
    uvec2 shifted = ids << uvec2(1u, 2u);
    ivec2 signed_shift = offsets >> 1u;
    int total = 0;
    for (int i = 0; i < 8; ++i) {
        switch (i % 4) {
            case 0:
                total += 1;
            case 1:
                total += 10;
                break;
            case 2:
                if (b > 3) continue;
                total -= 2;
                break;
            default:
                total *= 2;
        }
    }
    switch (int(a & 3u)) {
        case 0: v_counts = ivec3(1); break;
        default: v_counts = ivec3(total, b, signed_shift.y);
    }
    bool small = a < 100u && shifted.x >= shifted.y;
    uint fromFloat = uint(position.x * 255.0);
    int fromUint = int(a);
    v_bits = small ? fromFloat : uint(fromUint) + uint(gl_VertexID);
    v_color = vec4(float(a), float(b), float(total), float(shifted.y)) * 0.001;
    gl_Position = position;
}
