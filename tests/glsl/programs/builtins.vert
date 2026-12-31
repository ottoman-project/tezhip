attribute vec4 position;
varying vec4 v_a;
varying vec4 v_b;
void main() { v_a = position * 0.5; v_b = position.wzyx; gl_Position = position; }
