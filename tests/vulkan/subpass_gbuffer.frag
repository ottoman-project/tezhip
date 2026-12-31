#version 450
// Subpass 0 of tests/vulkan/subpass.c: the push constant color, and a constant factor.
layout(push_constant) uniform Triangle { vec4 color; vec2 corners[3]; float depth; } triangle;
layout(location = 0) out vec4 albedo;
layout(location = 1) out vec4 factor;
void main() {
    albedo = triangle.color;
    factor = vec4(0.25, 0.0, 0.0, 1.0);
}
