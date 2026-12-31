#version 450
// tests/vulkan/state.c's vertex formats: a half-float position, an RGBA8_UNORM color, an
// R32G32_SINT pair (on Tezhip Metal from a binding of 4-byte stride, so each vertex reads past
// its element into the next) and an R32_SINT base from a binding of stride 0, whose sum is
// passed on to vformat.frag.
layout(location = 0) in vec2 position;
layout(location = 1) in vec4 color;
layout(location = 2) in ivec2 pair;
layout(location = 3) in int base;
layout(location = 0) out vec4 out_color;
layout(location = 1) flat out int out_value;
void main() {
    gl_Position = vec4(position, 0.25, 1);
    out_color = color;
    out_value = pair.x + pair.y + base;
}
