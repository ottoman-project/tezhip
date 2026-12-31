#version 450
// tests/vulkan/push_block.c: the color words 60-63 of the push block give, out of 255.
layout(push_constant) uniform Block { uint words[64]; } block;
layout(location = 0) out vec4 color;
void main() { color = vec4(block.words[60], block.words[61], block.words[62], block.words[63]) / 255.0; }
