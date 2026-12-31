#version 300 es
// GLSL ES 3.00's sampler types in a vertex stage (level 0 implicit): 3D, arrays, integer and vs_shadow lookups.
layout(location = 0) in vec4 position;
uniform highp sampler3D vs_volume;
uniform highp isampler2DArray vs_layers;
uniform highp sampler2DShadow vs_shadow;
uniform highp usamplerCube vs_ids;
out vec4 v_value;
void main() {
    vec4 v = texture(vs_volume, position.xyz) + textureLod(vs_volume, position.zyx, 1.0) + textureOffset(vs_volume, position.xyz, ivec3(1, 0, -1));
    ivec4 i = texture(vs_layers, position.xyz) + texelFetch(vs_layers, ivec3(1, 2, 3), 0) + textureLodOffset(vs_layers, position.xyz, 0.0, ivec2(1, 1));
    float s = texture(vs_shadow, position.xyz) + textureProj(vs_shadow, position) + textureLod(vs_shadow, position.xyz, 0.0);
    uvec4 u = texture(vs_ids, position.xyz) + textureGrad(vs_ids, position.xyz, vec3(0.0), vec3(0.0));
    ivec3 sizes = textureSize(vs_volume, 0) + textureSize(vs_layers, 1) + ivec3(textureSize(vs_shadow, 0), 0) + ivec3(textureSize(vs_ids, 0), 0);
    v_value = v + vec4(i) + vec4(s) + vec4(u) + vec4(sizes, 1.0);
    gl_Position = position;
}
