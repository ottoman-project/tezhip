#version 450
// tests/vulkan/xfb.c's geometry stage on two streams: for each triangle, interleaved strips of 4 vertices (2 triangles)
// on stream 0 and 5 (3 triangles, the last without area) on stream 1. Stream 0's covers the right half of the target
// and captures (its place, the primitive, 0, 1) to buffer 0; stream 1's the left half and captures 10 + its place to
// buffer 1. The pipeline rasterizes stream 1.
layout(triangles) in;
layout(triangle_strip, max_vertices = 10) out;
layout(location = 0) in vec4 ids[];
layout(stream = 0, location = 0, xfb_buffer = 0, xfb_offset = 0, xfb_stride = 16) out vec4 value;
layout(stream = 1, location = 1, xfb_buffer = 1, xfb_offset = 0, xfb_stride = 4) out float tag;
void main() {
    for (int k = 0; k < 4; ++k) {
        vec2 corner = vec2(float(k & 1), float(k >> 1) * 2.0 - 1.0);
        value = vec4(float(k), float(gl_PrimitiveIDIn), 0.0, 1.0);
        gl_Position = vec4(corner.x, corner.y, 0.5, 1.0);
        EmitStreamVertex(0);
        tag = float(10 + k);
        gl_Position = vec4(corner.x - 1.0, corner.y, 0.5, 1.0);
        EmitStreamVertex(1);
    }
    tag = 14.0;
    EmitStreamVertex(1);
    EndStreamPrimitive(0);
    EndStreamPrimitive(1);
}
