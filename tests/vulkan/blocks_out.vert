#version 450
// A full-target triangle passing values through an output block whose members take their own
// locations and interpolation: a at 0, ids (flat, distinct per vertex) at 4, b just after at
// 5, c (noperspective) at 2. The smooth values are the same at every vertex.
layout(location = 0) out Block {
    vec4 a;
    layout(location = 4) flat ivec2 ids;
    vec2 b;
    layout(location = 2) noperspective float c;
} block;
void main() {
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    block.a = vec4(1.0, 2.0, 3.0, 4.0);
    block.ids = ivec2(10 * gl_VertexIndex + 1, 100);
    block.b = vec2(5.0, 6.0);
    block.c = 7.0;
}
