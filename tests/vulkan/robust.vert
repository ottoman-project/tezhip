#version 450
// tests/vulkan/robust.c: a point a pixel from its position, carrying a value read from a
// binding shorter than the draw.
layout(location = 0) in vec2 position;
layout(location = 1) in uint value;
layout(location = 0) flat out uint carried;
void main() {
    gl_Position = vec4(position, 0.0, 1.0);
    gl_PointSize = 1.0;
    carried = value;
}
