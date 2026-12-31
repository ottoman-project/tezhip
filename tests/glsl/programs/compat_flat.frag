#version 150 compatibility
flat in vec4 gl_Color;
out vec4 o;
void main() { o = gl_Color * gl_TexCoord[1]; }
