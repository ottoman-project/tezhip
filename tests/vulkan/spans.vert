#version 450
// tests/vulkan/spans.c: inputs and outputs spanning several locations. A per-instance mat4
// transform (its third column carries data, multiplied by z = 0), a mat2x3 and an array of
// two uvec2s feed three flat uvec4s, a flat mat2 and a smooth array of two floats.
layout(location = 0) in vec2 position;
layout(location = 1) in mat4 transform;
layout(location = 5) in mat2x3 small;
layout(location = 7) in uvec2 extras[2];
layout(location = 0) flat out uvec4 codes[3];
layout(location = 3) flat out mat2 pairs;
layout(location = 5) out float weights[2];
void main() {
    gl_Position = transform * vec4(position, 0.0, 1.0);
    codes[0] = uvec4(small[0], small[1].x);
    codes[1] = uvec4(small[1].yz, extras[0]);
    codes[2] = uvec4(extras[1], 20u, 9u);
    pairs = mat2(transform[2].xy, transform[2].zw);
    weights[0] = 0.5;
    weights[1] = 0.25;
}
