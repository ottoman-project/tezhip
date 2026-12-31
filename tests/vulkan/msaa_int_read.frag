#version 450
// tests/vulkan/msaa_int.c: each of a texel's four samples' red, read through a usampler2DMS.
layout(set = 0, binding = 0) uniform usampler2DMS samples;
layout(location = 0) out uvec4 result;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    result = uvec4(texelFetch(samples, p, 0).r, texelFetch(samples, p, 1).r, texelFetch(samples, p, 2).r, texelFetch(samples, p, 3).r);
}
