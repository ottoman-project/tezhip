#version 450
// A quad patch's corners (top left, top right, bottom left, bottom right) interpolated, scaled by
// push constant 1, tagged by its patch's tag and its last control point's.
layout(quads, equal_spacing, cw) in;
layout(location = 0) flat in uint ctag[];
layout(location = 1) patch in uint ptag;
layout(location = 0) flat out uint ftag;
layout(push_constant) uniform Push { float level; float scale; } push;
void main() {
    vec4 top = mix(gl_in[0].gl_Position, gl_in[1].gl_Position, gl_TessCoord.x);
    vec4 bottom = mix(gl_in[2].gl_Position, gl_in[3].gl_Position, gl_TessCoord.x);
    gl_Position = mix(top, bottom, gl_TessCoord.y);
    gl_Position.xy *= push.scale;
    ftag = ptag + 1000u * ctag[3];
}
