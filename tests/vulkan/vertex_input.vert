#version 450
// tests/vulkan/vertex_input.c's vertex stage: a position, a color and an unsigned pair, in whatever
// formats and bindings vkCmdSetVertexInputEXT lays them out; the pair becomes the alpha (x + y / 1000).
layout(location = 0) in vec2 position;
layout(location = 1) in vec4 color;
layout(location = 2) in uvec2 tag;
layout(location = 0) flat out vec4 shade;
void main() {
    gl_Position = vec4(position, 0.0, 1.0);
    shade = vec4(color.rgb, float(tag.x) + float(tag.y) / 1000.0);
}
