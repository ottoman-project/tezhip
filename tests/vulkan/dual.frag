#version 450
// tests/vulkan/blend_cull.c: two sources for the first attachment's blend, (0.25, 0.5, 0.75, 1)
// and, as Index 1, (1, 0.5, 0, 0.5).
layout(location = 0, index = 0) out vec4 color;
layout(location = 0, index = 1) out vec4 weight;
void main() {
    color = vec4(0.25, 0.5, 0.75, 1.0);
    weight = vec4(1.0, 0.5, 0.0, 0.5);
}
