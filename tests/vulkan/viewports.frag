#version 450
// The tag plus the viewport index, and the viewport index.
layout(location = 0) flat in uint gtag;
layout(location = 0) out uvec4 color;
void main() { color = uvec4(gtag + uint(gl_ViewportIndex), uint(gl_ViewportIndex), 7u, 1u); }
