#version 450
// tests/vulkan/dynamic.c: a quad over the rectangle (x0, y0, x1, y1, in target units) that
// set 0's dynamic uniform buffer at binding 1 holds, scaled by set 1's plain uniform buffer.
layout(set = 0, binding = 1) uniform Rect { vec4 rect; } r;
layout(set = 1, binding = 1) uniform Scale { vec4 scale; } s;
void main() {
    uint k = uint(gl_VertexIndex) % 6u;
    uint corner = k < 3u ? k : (k == 5u ? 3u : 5u - k);
    vec2 t = vec2(float(corner & 1u), float(corner >> 1u));
    vec2 p = mix(r.rect.xy, r.rect.zw, t) * s.scale.xy;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
