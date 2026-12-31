#version 450
// blocks_out.vert's values through a block whose members are wider than blocks_in.frag's inputs
// at their locations (an input may read fewer components): a at 0, ids (flat, ivec4 for ivec2)
// at 4, b (vec3 for vec2) just after at 5, c (noperspective, vec2 for float) at 2.
layout(location = 0) out Block {
    vec4 a;
    layout(location = 4) flat ivec4 ids;
    vec3 b;
    layout(location = 2) noperspective vec2 c;
} block;
void main() {
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    block.a = vec4(1.0, 2.0, 3.0, 4.0);
    block.ids = ivec4(10 * gl_VertexIndex + 1, 100, 77, 88);
    block.b = vec3(5.0, 6.0, 9.0);
    block.c = vec2(7.0, 8.0);
}
