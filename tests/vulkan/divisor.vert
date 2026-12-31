#version 450
// tests/vulkan/divisor.c: instance i draws a quad over cell i - first of a 4x2 grid of 8x8
// cells in a 32x16 target, passing on the per-instance attributes it read (divisors 1, 3, 0)
// and its instance index.
layout(location = 0) in uint every;
layout(location = 1) in uint third;
layout(location = 2) in uint first;
layout(push_constant) uniform Push { uint first_instance; };
layout(location = 0) flat out uvec4 values;
void main() {
    const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 0), vec2(1, 1), vec2(0, 1));
    uint cell = uint(gl_InstanceIndex) - first_instance;
    vec2 at = (vec2(cell % 4u, cell / 4u) + corners[gl_VertexIndex]) * vec2(0.5, 1.0) - 1.0;
    gl_Position = vec4(at, 0, 1);
    values = uvec4(every, third, first, uint(gl_InstanceIndex));
}
