precision mediump float;
uniform sampler2D layers[2];
uniform samplerCube sky;
varying vec4 v_uv;
vec4 sample_twice(sampler2D s, vec2 uv) { return texture2D(s, uv) + texture2D(s, uv * 2.0, 1.0); }
void main() {
    vec4 c = sample_twice(layers[0], v_uv.xy) + texture2D(layers[1], v_uv.zw);
    c += texture2DProj(layers[0], v_uv.xyz) + texture2DProj(layers[1], v_uv, 0.5);
    c += textureCube(sky, v_uv.xyz) + textureCube(sky, v_uv.zyx, -1.0);
    gl_FragColor = c;
}
