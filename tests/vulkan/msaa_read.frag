#version 450
// Each sample of a multisampled image's texel, packed as RGBA8, samples past `count` zero.
layout(set = 0, binding = 0) uniform sampler2DMS samples;
layout(push_constant) uniform Count { int count; } info;
layout(location = 0) out uvec4 packed_samples;
uint pack(vec4 c) {
    uvec4 b = uvec4(round(clamp(c, 0.0, 1.0) * 255.0));
    return b.x | (b.y << 8) | (b.z << 16) | (b.w << 24);
}
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    uvec4 result = uvec4(0);
    for (int i = 0; i < info.count; ++i) result[i] = pack(texelFetch(samples, at, i));
    packed_samples = result;
}
