#version 450
// tests/vulkan/shadow.c: comparisons against a 4x4 depth image whose texel (x, y) holds
// (x + 4y) / 16, through a LESS sampler with nearest filtering and clamped addressing; a
// fetch from a color image with an offset; the same image through an unnormalized sampler;
// and comparisons against each face of a depth cube, face f holding f / 8 + 0.05. Each pixel
// reads its own texel and packs the results: x the three comparisons' bits, y the fetch,
// z the unnormalized read, w the cube faces that pass.
layout(set = 0, binding = 0) uniform sampler2DShadow shadow;
layout(set = 0, binding = 1) uniform sampler2D colors;
layout(set = 0, binding = 2) uniform sampler2D texels;
layout(set = 0, binding = 3) uniform samplerCubeShadow cube;
layout(location = 0) out uvec4 result;
const vec3 faces[6] = vec3[6](vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1));
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec2 uv = (vec2(p) + 0.5) / 4.0;
    float a = texture(shadow, vec3(uv, 0.5));
    float b = textureProj(shadow, vec4(uv * 2.0, 1.0, 2.0));
    float c = textureLodOffset(shadow, vec3(uv, 0.3), 0.0, ivec2(1, 0));
    vec4 f = texelFetchOffset(colors, ivec2(p.x & 2, p.y), 0, ivec2(1, 0));
    vec4 u = textureLod(texels, vec2(p) + 0.5, 0.0);
    uint passing = 0u;
    for (int k = 0; k < 6; ++k) passing |= uint(texture(cube, vec4(faces[k], 0.4))) << uint(k);
    result = uvec4(uint(a) | uint(b) << 1 | uint(c) << 2, uint(round(f.r * 255.0)), uint(round(u.r * 255.0)), passing);
}
