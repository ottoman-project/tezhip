// Textures: a vertex lookup at a level, projective lookups, a cube map, sampler arrays and a sampler argument.
attribute vec4 position;
uniform sampler2D heights;
varying vec4 v_uv;
void main() {
    float h = texture2DLod(heights, position.xy, 0.0).r + texture2D(heights, position.zw).g + texture2DProjLod(heights, position.xyw, 1.0).b;
    v_uv = position + vec4(h);
    gl_Position = position + texture2DProj(heights, position).a;
}
