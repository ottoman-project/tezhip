#version 450
// tests/vulkan/graphics_library.c's fragment stage: set 1's base color plus the tint.
layout(set = 1, binding = 0) uniform Base { vec4 base; } b;
layout(location = 0) in vec4 tint;
layout(location = 0) out vec4 color;
void main() { color = b.base + tint; }
