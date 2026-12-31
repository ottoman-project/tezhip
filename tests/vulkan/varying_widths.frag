#version 450
// tests/vulkan/varying_widths.c: reads fewer components than its vertex stage writes at each
// location, as Vulkan allows: a vec2 of a vec4, an int of an ivec3, a float of a vec2.
layout(location = 0) in vec2 a;
layout(location = 1) flat in int b;
layout(location = 2) in float c;
layout(location = 0) out vec4 color;
void main() { color = vec4(a.x, a.y, float(b) / 255.0, c); }
