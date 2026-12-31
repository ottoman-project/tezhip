#version 300 es
precision highp float;
in vec4 v_values;
flat in int v_index;
out vec4 color;
void main() {
    color = v_values * float(v_index);
    gl_FragDepth = clamp(v_values.w, 0.0, 1.0);
}
