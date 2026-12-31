#version 130
varying vec2 v_uv;
noperspective in float v_depth;
uniform int tint;
void main() {
    gl_FragColor = vec4(v_uv, v_depth, 1) * (tint + 0.5);
}
