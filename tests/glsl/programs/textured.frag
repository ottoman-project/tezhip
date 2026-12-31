precision mediump float;
uniform sampler2D tex;
uniform float alpha;
varying vec2 v_uv;
varying vec4 v_tint;
void main() {
    vec4 c = texture2D(tex, v_uv) * v_tint;
    if (c.a < 0.01) discard;
    gl_FragColor = vec4(c.rgb, c.a * alpha);
}
