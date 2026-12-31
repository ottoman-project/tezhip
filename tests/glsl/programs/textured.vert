// A textured quad: position and coordinate attributes, a transform, a tint.
attribute vec4 position;
attribute vec2 uv;
uniform mat4 transform;
uniform bool flip;
varying vec2 v_uv;
varying vec4 v_tint;
void shade(in vec2 c, out vec4 tint) { tint = vec4(c, 0.5, 1.0); }
void main() {
    v_uv = flip ? vec2(uv.x, 1.0 - uv.y) : uv;
    shade(uv, v_tint);
    for (int i = 0; i < 2; i++) { v_tint.z += 0.25; }
    gl_Position = transform * position;
    gl_PointSize = 4.0;
}
