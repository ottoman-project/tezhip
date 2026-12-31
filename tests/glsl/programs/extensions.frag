// The extensions Rumi offers: derivatives and texture levels in fragment shaders, gl_FragData.
#extension GL_OES_standard_derivatives : enable
#extension GL_EXT_shader_texture_lod : enable
precision mediump float;
uniform sampler2D tex;
uniform samplerCube cube;
varying vec2 v_uv;
void main() {
    vec2 dx = dFdx(v_uv);
    vec2 dy = dFdy(v_uv);
    vec4 c = texture2DLodEXT(tex, v_uv, 2.0) + texture2DGradEXT(tex, v_uv, dx, dy) + texture2DProjLodEXT(tex, vec3(v_uv, 1.0), 0.0);
    c += textureCubeLodEXT(cube, vec3(v_uv, 1.0), 1.0) + textureCubeGradEXT(cube, vec3(v_uv, 1.0), vec3(dx, 0.0), vec3(dy, 0.0));
    gl_FragData[0] = c * fwidth(v_uv.x);
}
