#version 450
// tests/vulkan/varying_widths.c's second pair's fragment stage (components.frag), also writing the
// depth, which the test's pass (no depth attachment) ignores, as Vulkan specifies: Metal refuses a
// function writing depth there, so Tezhip compiles it without that output, its only variant.
layout(location = 0, component = 0) in float x;
layout(location = 0, component = 1) in float y;
layout(location = 1, component = 0) flat in int b;
layout(location = 1, component = 1) flat in int other;
layout(location = 2) in float c;
layout(location = 0, component = 0) out vec2 rg;
layout(location = 0, component = 2) out float blue;
layout(location = 0, component = 3) out float alpha;
void main() {
    rg = vec2(x, y);
    blue = float(b + other - 99) / 255.0;
    alpha = c;
    gl_FragDepth = 0.5;
}
