#version 450
// Point mode over a quad patch (TEZHIP_TESSELLATION_POINTS): its corners (top left, top right,
// bottom left, bottom right) interpolated, a point a domain point, tagged as the quads are.
layout(quads, equal_spacing, cw, point_mode) in;
layout(location = 0) flat in uint ctag[];
layout(location = 1) patch in uint ptag;
layout(location = 0) flat out uint ftag;
void main() {
    vec4 top = mix(gl_in[0].gl_Position, gl_in[1].gl_Position, gl_TessCoord.x);
    vec4 bottom = mix(gl_in[2].gl_Position, gl_in[3].gl_Position, gl_TessCoord.x);
    gl_Position = mix(top, bottom, gl_TessCoord.y);
    ftag = ptag + 1000u * ctag[3];
}
