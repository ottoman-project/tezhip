#version 450
// tests/vulkan/patch_points.c's evaluation stage: the quad of the patch's control points 0-3, its
// size passed on.
layout(quads, equal_spacing, ccw) in;
layout(location = 0) patch in float points;
layout(location = 0) flat out float size;
void main() {
    vec4 top = mix(gl_in[0].gl_Position, gl_in[1].gl_Position, gl_TessCoord.x);
    vec4 bottom = mix(gl_in[3].gl_Position, gl_in[2].gl_Position, gl_TessCoord.x);
    gl_Position = mix(top, bottom, gl_TessCoord.y);
    size = points;
}
