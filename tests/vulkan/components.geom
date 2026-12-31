#version 450
// tests/vulkan/varying_widths.c: components.vert's varyings through a geometry stage, read and
// re-emitted packed by component as they were written (two floats at location 0, two ints at 1).
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0, component = 0) in float x[];
layout(location = 0, component = 1) in float y[];
layout(location = 1, component = 0) flat in int b[];
layout(location = 1, component = 1) flat in int other[];
layout(location = 2) in float c[];
layout(location = 0, component = 0) out float ox;
layout(location = 0, component = 1) out float oy;
layout(location = 1, component = 0) flat out int ob;
layout(location = 1, component = 1) flat out int oother;
layout(location = 2) out float oc;
void main() {
    for (int v = 0; v < 3; ++v) {
        gl_Position = gl_in[v].gl_Position;
        ox = x[v]; oy = y[v]; ob = b[v]; oother = other[v]; oc = c[v];
        EmitVertex();
    }
    EndPrimitive();
}
