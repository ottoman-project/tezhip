#version 150 compatibility
uniform sampler2DRect rect;
uniform sampler2DRectShadow rect_depth;
uniform sampler1DArrayShadow layered_depth;
uniform sampler2DShadow depth;
uniform sampler2D image;
uniform sampler3D volume;
uniform samplerCube sky;
uniform isampler2DMSArray multi;
in vec4 v_value;
out vec4 color;
void main() {
    vec4 p = v_value;
    vec4 c = texture(rect, p.xy) + textureProj(rect, p) + textureOffset(rect, p.xy, ivec2(1, 0)) + texelFetch(rect, ivec2(2, 3));
    c += vec4(texture(rect_depth, p.xyz)) + vec4(texture(layered_depth, p.xyz)) + vec4(textureSize(rect), textureSize(multi).xy);
    c += shadow2D(depth, p.xyz) + shadow2DProj(depth, p) + shadow2DRect(rect_depth, p.xyz) + texture2D(image, p.xy, 0.5);
    c += texture2DProj(image, p) + texture2DLod(image, p.xy, 1.0) + texture3D(volume, p.xyz) + textureCube(sky, p.xyz) + texture2DRect(rect, p.xy);
    c += vec4(texelFetch(multi, ivec3(1, 2, 0), 1)) + vec4(noise1(p.x), noise3(p.xy));
    color = c;
}
