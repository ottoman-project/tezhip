#version 450
// tests/vulkan/arrays.c: descriptor arrays indexed dynamically. Column x reads colors[x % 4]
// (1x1 images); row y reads a 4x1 image at u = 1.3 through samplers[y] for y < 2 or through
// the single `extra` sampler, which differ only in addressing.
layout(set = 0, binding = 0) uniform sampler2D colors[4];
layout(set = 0, binding = 1) uniform sampler samplers[2];
layout(set = 0, binding = 2) uniform sampler extra;
layout(set = 0, binding = 3) uniform texture2D plain;
layout(location = 0) out vec4 result;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 color = texture(colors[p.x % 4], vec2(0.5));
    int s = p.y % 3;
    vec4 addressed;
    if (s == 2) addressed = texture(sampler2D(plain, extra), vec2(1.3, 0.5));
    else addressed = texture(sampler2D(plain, samplers[s]), vec2(1.3, 0.5));
    result = vec4(color.r, color.g, addressed.r, 1.0);
}
