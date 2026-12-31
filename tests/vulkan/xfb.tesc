#version 450
// tests/vulkan/xfb.c's tessellation control stage: its patch of 3 as it comes, inner level 2 and outer levels 1 (3
// triangles around the centre).
layout(vertices = 3) out;
layout(location = 0) in vec4 ids[];
layout(location = 0) out vec4 point_ids[];
void main() {
    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;
    point_ids[gl_InvocationID] = ids[gl_InvocationID];
    gl_TessLevelInner[0] = 2.0;
    gl_TessLevelOuter[0] = 1.0;
    gl_TessLevelOuter[1] = 1.0;
    gl_TessLevelOuter[2] = 1.0;
}
