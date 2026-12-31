#version 450
// tests/vulkan/dynamic.c: the sum of set 0's plain uniform buffer (binding 0) and dynamic one
// (binding 2), and set 1's dynamic one (binding 0).
layout(set = 0, binding = 0) uniform Base { vec4 base; } b;
layout(set = 0, binding = 2) uniform Color { vec4 color; } c;
layout(set = 1, binding = 0) uniform Tint { vec4 tint; } t;
layout(location = 0) out vec4 o;
void main() { o = b.base + c.color + t.tint; }
