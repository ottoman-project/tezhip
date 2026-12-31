#version 450
// tests/vulkan/spans.c: an array of two outputs, one a color attachment each.
layout(location = 0) flat in uvec4 codes[3];
layout(location = 3) flat in mat2 pairs;
layout(location = 5) in float weights[2];
layout(location = 0) out uvec4 colors[2];
void main() {
    colors[0] = codes[0] + codes[2];
    colors[1] = codes[1] + uvec4(uint(pairs[0].x * 10.0 + pairs[0].y), uint(pairs[1].x * 10.0 + pairs[1].y),
        uint(round(weights[0] * 1000.0)), uint(round(weights[1] * 1000.0)));
}
