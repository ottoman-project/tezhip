#version 300 es
// GLSL ES 3.00's interface: placed and unplaced vertex inputs (a matrix's columns), flat, smooth and centroid
// outputs (centroid only on the fragment side), an invariant output, outputs the fragment stage does not read, and
// uniforms of uint and non-square matrix types in the default block.
layout(location = 3) in mat2 turn;
in vec4 position;
in highp uint tag;
uniform mat3x4 frame;
uniform uvec3 counts;
uniform mat2x3 sheet[2];
flat out uint v_tag;
smooth out vec3 v_normal;
out vec2 v_uv;
invariant out vec4 v_unused;
void main() {
    v_tag = tag + counts.z;
    v_normal = (frame * vec3(turn * position.xy, 1.0)).xyz + sheet[1] * vec2(1.0);
    v_uv = position.zw;
    v_unused = position;
    gl_Position = position;
}
