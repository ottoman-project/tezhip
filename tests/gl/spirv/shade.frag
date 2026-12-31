#version 460 core
layout(constant_id = 1) const int steps = 1;
layout(location = 0) in vec4 color;
layout(location = 1) flat in ivec2 whole;
layout(location = 9) uniform sampler2D marks[2];
layout(binding = 4) uniform sampler2D bound;
layout(location = 0) out vec4 result;
void main() {
    vec4 sum = color;
    for (int k = 0; k < steps; k++) sum.r += 0.125;
    sum.g += float(whole.x * whole.y) / 60.0;
    sum += texture(marks[1], vec2(0.5)) + texture(bound, vec2(0.5));
    result = sum;
}
