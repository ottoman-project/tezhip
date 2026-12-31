#version 450
// tests/vulkan/state.c's vertex formats: the color's red, green and blue, and the integer
// value over 255 as alpha.
layout(location = 0) in vec4 color;
layout(location = 1) flat in int value;
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(color.rgb, float(value) / 255.0); }
