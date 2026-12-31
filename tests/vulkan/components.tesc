#version 450
// tests/vulkan/varying_widths.c: components.vert's varyings through a tessellation control stage
// (one patch of three control points), read and written packed by component as they were written
// (two floats at location 0, two ints at 1), and a patch varying packed beside a float.
layout(vertices = 3) out;
layout(location = 0, component = 0) in float x[];
layout(location = 0, component = 1) in float y[];
layout(location = 1, component = 0) flat in int b[];
layout(location = 1, component = 1) flat in int other[];
layout(location = 2) in float c[];
layout(location = 0, component = 0) out float ox[];
layout(location = 0, component = 1) out float oy[];
layout(location = 1, component = 0) flat out int ob[];
layout(location = 1, component = 1) flat out int oother[];
layout(location = 2) out float oc[];
layout(location = 3, component = 0) patch out float scale;
layout(location = 3, component = 2) patch out float shift;
void main() {
    ox[gl_InvocationID] = x[gl_InvocationID];
    oy[gl_InvocationID] = y[gl_InvocationID];
    ob[gl_InvocationID] = b[gl_InvocationID];
    oother[gl_InvocationID] = other[gl_InvocationID];
    oc[gl_InvocationID] = c[gl_InvocationID];
    if (gl_InvocationID == 0) {
        gl_TessLevelOuter[0] = 1.0; gl_TessLevelOuter[1] = 1.0; gl_TessLevelOuter[2] = 1.0;
        gl_TessLevelInner[0] = 1.0;
        scale = 1.0;
        shift = 0.0;
    }
    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;
}
