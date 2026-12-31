#version 450
// Null vertex buffers (robustness2's nullDescriptor; checked by tests/vulkan/nulls.c): `single`
// (R32_SFLOAT) and `pair` (R8G8_UINT) read zeros converted by their formats, (0, 0, 0, 1), from
// a null buffer; `single` reads (1, 0, 0, 1) from the real buffer bound before it. Points are one
// pixel wide.
layout(location = 0) in vec2 position;
layout(location = 1) in vec4 single;
layout(location = 2) in uvec4 pair;
layout(location = 0) out vec4 color;
void main() {
    gl_Position = vec4(position, 0.0, 1.0);
    gl_PointSize = 1.0;
    color = vec4(single.x + single.y + single.z, float(pair.w), float(pair.x + pair.y + pair.z), single.w);
}
