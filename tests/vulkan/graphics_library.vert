#version 450
// tests/vulkan/graphics_library.c's pre-rasterization stage: a quad from the vertex input interface,
// moved by set 0's shift (a set of its own layout's, independent of the fragment stage's), passing
// set 0's tint on.
layout(set = 0, binding = 0) uniform Shift { vec4 tint; vec2 shift; } u;
layout(location = 0) in vec2 position;
layout(location = 0) out vec4 tint;
void main() {
    gl_Position = vec4(position + u.shift, 0.0, 1.0);
    tint = u.tint;
}
