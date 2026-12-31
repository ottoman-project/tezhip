#version 300 es
precision mediump float;
uniform sampler2D image;
uniform samplerCube sky;
uniform lowp int level;
in vec3 v_coordinate;
in vec4 v_projected;
out vec4 color;
void main() {
    vec2 uv = v_coordinate.xy;
    vec4 c = texture(image, uv) + texture(image, uv, 1.5) + textureProj(image, v_projected) + textureProj(image, v_projected.xyw, -0.5);
    c += textureLod(image, uv, 1.0) + textureOffset(image, uv, ivec2(1, -1)) + textureOffset(image, uv, ivec2(2, 0), 0.5);
    c += texelFetch(image, ivec2(3, 4), level) + texelFetchOffset(image, ivec2(3, 4), 0, ivec2(-1, 1));
    c += textureProjOffset(image, v_projected, ivec2(0, 1)) + textureLodOffset(image, uv, 2.0, ivec2(1, 1));
    c += textureProjLod(image, v_projected.xyw, 0.0) + textureProjLodOffset(image, v_projected, 1.0, ivec2(-2, 3));
    c += textureGrad(image, uv, dFdx(uv), dFdy(uv)) + textureGradOffset(image, uv, vec2(0.01), vec2(0.02), ivec2(1, 0));
    c += textureProjGrad(image, v_projected, vec2(0.01), vec2(0.0)) + textureProjGradOffset(image, v_projected.xyw, vec2(0.0), vec2(0.01), ivec2(0, -1));
    c += texture(sky, v_coordinate) + textureLod(sky, v_coordinate, 0.5) + textureGrad(sky, v_coordinate, vec3(0.1), vec3(0.0));
    ivec2 size = textureSize(sky, 1) + textureSize(image, level);
    color = c * float(size.x + size.y) + fwidth(c);
}
