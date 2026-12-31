#version 450
// tests/vulkan/mask_lod.c: the texture at the level its implicit derivatives choose.
layout(set = 0, binding = 0) uniform sampler2D levels;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
void main() { color = texture(levels, uv); }
