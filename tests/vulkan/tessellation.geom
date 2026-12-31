#version 450
// After the tessellation stages (TEZHIP_TESSELLATION_GEOMETRY): each tessellated triangle drawn
// by both of two invocations, the first's tagged 0xdead and the second's with its vertices' tags
// (rasterization order keeps the second's), with its input primitive id, which is its patch's
// index in its instance (the evaluation stage's).
layout(triangles, invocations = 2) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) flat in uint ftag[];
layout(location = 0) flat out uint gtag;
void main() {
    for (int k = 0; k < 3; ++k) {
        gl_Position = gl_in[k].gl_Position;
        gtag = gl_InvocationID == 0 ? 0xdeadu : ftag[k];
        gl_PrimitiveID = gl_PrimitiveIDIn;
        EmitVertex();
    }
}
