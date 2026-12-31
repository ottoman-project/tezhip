#version 450
// tests/vulkan/mrt.c: the pushed color to slot 0, the fragment's pixel as integers to slot
// 1, and half the color to slot 3; the pass leaves slot 2 unused.
layout(push_constant) uniform Push { vec4 rect; vec4 color; float depth; } push;
layout(location = 0) out vec4 color0;
layout(location = 1) out uvec4 pixel;
layout(location = 3) out vec4 color3;
void main() {
    color0 = push.color;
    pixel = uvec4(uvec2(gl_FragCoord.xy), 7u, 9u);
    color3 = push.color * 0.5;
}
