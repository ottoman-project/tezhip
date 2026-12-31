#version 300 es
precision mediump float;
flat in uint v_tag;
in vec3 v_normal;
centroid in vec2 v_uv;
out vec4 color;
void main() {
    color = vec4(normalize(v_normal) * 0.5 + 0.5, float(v_tag & 1u)) + vec4(v_uv, 0.0, 0.0);
}
