precision mediump float;
varying mat4 out0;
varying mat3 out1;
void main() { gl_FragColor = out0[0] + vec4(out1[2], 1.0); }
