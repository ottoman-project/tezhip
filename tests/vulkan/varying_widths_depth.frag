#version 450
// tests/vulkan/varying_widths.c: varying_widths.frag, also writing the depth, which the test's
// pass (one color attachment, no depth) ignores, as Vulkan specifies; Metal refuses a function
// writing depth there, so Tezhip compiles it without that output, with the narrower reads.
layout(location = 0) in vec2 a;
layout(location = 1) flat in int b;
layout(location = 2) in float c;
layout(location = 0) out vec4 color;
void main() {
    color = vec4(a.x, a.y, float(b) / 255.0, c);
    gl_FragDepth = 0.5;
}
