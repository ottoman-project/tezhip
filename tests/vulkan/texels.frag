#version 450
// An 8x8 pass whose fragments read texel y * 8 + x of an RGBA8 UNORM uniform texel buffer
// (tests/vulkan/texels.c).
layout(set = 0, binding = 0) uniform samplerBuffer colors;
layout(location = 0) out vec4 color;
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    color = texelFetch(colors, at.y * 8 + at.x);
}
