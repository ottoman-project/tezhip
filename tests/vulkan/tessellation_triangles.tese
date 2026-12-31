#version 450
// A triangle patch's corners weighted by the coordinate, scaled by push constant 1, tagged as
// the quads are.
layout(triangles, fractional_odd_spacing, ccw) in;
layout(location = 0) flat in uint ctag[];
layout(location = 1) patch in uint ptag;
layout(location = 0) flat out uint ftag;
layout(push_constant) uniform Push { float level; float scale; } push;
void main() {
    gl_Position = gl_TessCoord.x * gl_in[0].gl_Position + gl_TessCoord.y * gl_in[1].gl_Position + gl_TessCoord.z * gl_in[2].gl_Position;
    gl_Position.xy *= push.scale;
    ftag = ptag + 1000u * ctag[3];
}
