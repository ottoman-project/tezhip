#version 450
// White when the invocation shades one sample (its coverage input holding that sample
// alone, as sample shading of every sample gives), else magenta.
layout(location = 0) out vec4 color;
void main() { color = bitCount(gl_SampleMaskIn[0]) == 1 ? vec4(1.0) : vec4(1.0, 0.0, 1.0, 1.0); }
