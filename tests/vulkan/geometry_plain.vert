#version 450
// The 4x4 texels at the top left of a 16x16 target, as a strip.
void main() {
    vec2 corners[4] = vec2[4](vec2(-1.0, -1.0), vec2(-0.5, -1.0), vec2(-1.0, -0.5), vec2(-0.5, -0.5));
    gl_Position = vec4(corners[gl_VertexIndex], 0.0, 1.0);
}
