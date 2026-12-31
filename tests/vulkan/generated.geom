#version 450
// tests/vulkan/generated.c's geometry stage, declaring no Xfb (a primitives-generated query counts it alone): for each
// triangle, on stream 0 (rasterized) a strip of 4 vertices over the target's left half (2 triangles), then a strip of
// 2 + n vertices at one point (n triangles without area; n its first vertex's ids.x / 3, of xfb.geom.vert, modulo 3);
// on stream 1 a strip of 6 vertices (4 triangles).
layout(triangles) in;
layout(triangle_strip, max_vertices = 14) out;
layout(location = 0) in vec4 ids[];
layout(stream = 1, location = 1) out float tag;
void main() {
    for (int k = 0; k < 4; ++k) {
        gl_Position = vec4(float(k & 1) - 1.0, float(k >> 1) * 2.0 - 1.0, 0.5, 1.0);
        EmitStreamVertex(0);
    }
    EndStreamPrimitive(0);
    const int extra = 2 + (int(ids[0].x + 0.5) / 3) % 3;
    for (int k = 0; k < extra; ++k) {
        gl_Position = vec4(0.5, 0.5, 0.5, 1.0);
        EmitStreamVertex(0);
    }
    EndStreamPrimitive(0);
    for (int k = 0; k < 6; ++k) {
        tag = float(k);
        EmitStreamVertex(1);
    }
    EndStreamPrimitive(1);
}
