#version 450
// tests/vulkan/sample_mask.c: red, and the coverage input in green (in fifteenths).
layout(location = 0) out vec4 color;
void main() { color = vec4(1.0, float(gl_SampleMaskIn[0]) / 15.0, 0.0, 1.0); }
