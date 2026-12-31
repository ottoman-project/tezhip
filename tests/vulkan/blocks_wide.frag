#version 450
#extension GL_ARB_gpu_shader_int64 : require
// blocks_wide.vert's varyings as separate inputs at their locations: (1, 101, 6, 7) when every
// word arrives where it belongs (a - high; b.x + b.y + c.x - c.y + c.z / high; the sum of d; e.y).
const int64_t high = int64_t(1) << 40;
layout(location = 0) flat in int64_t a;
layout(location = 1) flat in i64vec2 b;
layout(location = 2) flat in u64vec3 c;
layout(location = 4) flat in i64vec4 d;
layout(location = 6) in vec2 e;
layout(location = 0) out vec4 color;
void main() {
    int64_t y = b.x + b.y + int64_t(c.x - c.y) + int64_t(c.z / uint64_t(high));
    color = vec4(float(a - high), float(y), float(d.x + d.y + d.z + d.w), e.y);
}
