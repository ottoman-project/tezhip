precision mediump float;
varying float v_value;
void main() {
    if (v_value < -0.5) discard;
    float a = v_value;
    bool b = a > 0.5 ^^ a < 0.25;
    gl_FragColor = vec4(a, b ? 1.0 : 0.0, float(!b), 1.0);
}
