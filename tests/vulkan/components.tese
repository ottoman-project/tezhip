#version 450
// tests/vulkan/varying_widths.c: the control stage's packed varyings, interpolated over the patch
// (every control point's values are the same) and re-emitted packed for components.frag; the
// patch's packed pair (1 and 0) scales and shifts the position, leaving it as it was.
layout(triangles, equal_spacing, ccw) in;
layout(location = 0, component = 0) in float x[];
layout(location = 0, component = 1) in float y[];
layout(location = 1, component = 0) flat in int b[];
layout(location = 1, component = 1) flat in int other[];
layout(location = 2) in float c[];
layout(location = 3, component = 0) patch in float scale;
layout(location = 3, component = 2) patch in float shift;
layout(location = 0, component = 0) out float ox;
layout(location = 0, component = 1) out float oy;
layout(location = 1, component = 0) flat out int ob;
layout(location = 1, component = 1) flat out int oother;
layout(location = 2) out float oc;
void main() {
    vec3 w = gl_TessCoord;
    gl_Position = (w.x * gl_in[0].gl_Position + w.y * gl_in[1].gl_Position + w.z * gl_in[2].gl_Position) * scale + vec4(shift);
    ox = w.x * x[0] + w.y * x[1] + w.z * x[2];
    oy = w.x * y[0] + w.y * y[1] + w.z * y[2];
    ob = b[0];
    oother = other[0];
    oc = w.x * c[0] + w.y * c[1] + w.z * c[2];
}
