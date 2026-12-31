#version 300 es
// GLSL ES 3.00's texture functions over sampler2D and samplerCube, in a vertex stage (level 0 implicit) too.
layout(location = 0) in vec4 position;
uniform sampler2D heights;
out vec3 v_coordinate;
out vec4 v_projected;
void main() {
    float h = texture(heights, position.xy).r + textureLod(heights, position.zw, 2.0).g + textureOffset(heights, position.xy, ivec2(-8, 7)).b;
    h += texelFetch(heights, ivec2(position.xy * 16.0), 1).a + float(textureSize(heights, 0).x);
    v_coordinate = position.xyz;
    v_projected = vec4(position.xy, h, 2.0);
    gl_Position = position + vec4(0.0, h, 0.0, 0.0);
}
