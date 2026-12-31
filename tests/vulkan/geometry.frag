#version 450
layout(location = 0) flat in uint gtag;
layout(location = 0) out uvec4 color;
void main() { color = uvec4(gtag, uint(gl_PrimitiveID), 7u, 1u); }
