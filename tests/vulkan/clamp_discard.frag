#version 450
// tests/vulkan/clamp_discard.c's fragment stage: red, discarding where the push constant is 0 (the
// test passes 1, so it never does; that it can is what matters).
layout(push_constant) uniform Push { uint keep; } p;
layout(location = 0) out vec4 color;
void main() {
    if (p.keep == 0u) discard;
    color = vec4(1.0, 0.0, 0.0, 1.0);
}
