#version 450
// tests/vulkan/tess_origin.c's evaluation stage: quads, equal spacing, clockwise; each point the
// patch's corners interpolated, u along its first edge and v down it.
layout(quads, equal_spacing, cw) in;
void main() {
    vec4 top = mix(gl_in[0].gl_Position, gl_in[1].gl_Position, gl_TessCoord.x);
    vec4 bottom = mix(gl_in[3].gl_Position, gl_in[2].gl_Position, gl_TessCoord.x);
    gl_Position = mix(top, bottom, gl_TessCoord.y);
}
