#version 450
// tests/vulkan/indirect.c: red encodes the cell, (cell + 1) * 15 of 255; blue marks
// indexed draws.
layout(push_constant) uniform Push { uint indexed; } push;
layout(location = 0) flat in uint cell;
layout(location = 0) out vec4 color;
void main() {
    color = vec4(float((cell + 1u) * 15u) / 255.0, 1.0, push.indexed != 0u ? 1.0 : 0.0, 1.0);
}
