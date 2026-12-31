#version 450
// tests/vulkan/clip_control.c's tessellation evaluation stage: the triangle's corners, so the clip z remap applies
// to the tessellator's output vertices.
layout(triangles, equal_spacing, ccw) in;
void main() {
    gl_Position = gl_TessCoord.x * gl_in[0].gl_Position + gl_TessCoord.y * gl_in[1].gl_Position +
        gl_TessCoord.z * gl_in[2].gl_Position;
}
