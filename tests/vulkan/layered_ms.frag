#version 450
// tests/vulkan/layered.c: white in the float slot, (7, 8, 9, 10) in the integer one.
layout(location = 0) out vec4 color;
layout(location = 1) out uvec4 integer;
void main() {
    color = vec4(1.0);
    integer = uvec4(7, 8, 9, 10);
}
