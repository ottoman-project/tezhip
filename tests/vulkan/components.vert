#version 450
// tests/vulkan/varying_widths.c's second pair: varyings packed by component, a full-screen triangle.
layout(location = 0, component = 0) out float x;
layout(location = 0, component = 1) out float y;
layout(location = 1, component = 0) flat out int b;
layout(location = 1, component = 1) flat out int other;
layout(location = 2) out float c;
void main() {
    vec2 corner = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    x = 0.25;
    y = 0.5;
    b = 7;
    other = 99;
    c = 0.125;
}
