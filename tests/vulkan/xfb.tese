#version 450
// tests/vulkan/xfb.c's tessellation evaluation stage: each vertex captures (its coordinate, the patch's primitive id)
// to buffer 0 and (the control points' vertex indices weighted by its coordinate, the instance) to buffer 1.
layout(triangles, ccw) in;
layout(location = 0) in vec4 point_ids[];
layout(location = 0, xfb_buffer = 0, xfb_offset = 0, xfb_stride = 16) out vec4 coord;
layout(location = 1, xfb_buffer = 1, xfb_offset = 0, xfb_stride = 8) out vec2 source;
void main() {
    vec3 c = gl_TessCoord;
    coord = vec4(c, float(gl_PrimitiveID));
    source = vec2(point_ids[0].x * c.x + point_ids[1].x * c.y + point_ids[2].x * c.z, point_ids[0].y);
    gl_Position = gl_in[0].gl_Position * c.x + gl_in[1].gl_Position * c.y + gl_in[2].gl_Position * c.z;
}
