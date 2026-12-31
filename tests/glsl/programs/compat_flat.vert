#version 150 compatibility
flat out vec4 gl_FrontColor;
out vec4 gl_TexCoord[4];
void main() { gl_FrontColor = gl_Color; for (int i=0;i<4;i++) gl_TexCoord[i] = vec4(i); gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex; }
