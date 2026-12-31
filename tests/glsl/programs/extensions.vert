attribute vec4 position;
varying vec2 v_uv;
void main() { v_uv = position.xy; gl_Position = position; }
