#version 300 es
precision mediump float;
in vec2 v_uv[2];
uniform int pick;
layout(location = 1) out vec4 colors[3];
void main() {
    vec4 options[2] = vec4[2](vec4(v_uv[0], 0.0, 1.0), vec4(v_uv[1], 1.0, 1.0));
    colors[0] = options[pick];
    colors[1] = options[1 - pick];
    colors[2] = vec4(float(options.length()));
}
