#version 450
// tests/vulkan/generated.c's tessellation evaluation stage, declaring no Xfb: xfb.tesc's patch of 3 triangles, its
// points between the control points (on their line, so without area), each passing on its patch's first control point's
// ids (xfb.geom.vert's) to a geometry stage after it.
layout(triangles, ccw) in;
layout(location = 0) in vec4 point_ids[];
layout(location = 0) out vec4 ids;
void main() {
    vec3 c = gl_TessCoord;
    ids = point_ids[0];
    gl_Position = gl_in[0].gl_Position * c.x + gl_in[1].gl_Position * c.y + gl_in[2].gl_Position * c.z;
}
