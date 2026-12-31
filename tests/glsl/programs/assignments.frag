precision mediump float;
varying vec4 v_color;
void main() { vec4 c = v_color; c.rgb = c.bgr; c.a = 1.0; gl_FragColor = c; }
