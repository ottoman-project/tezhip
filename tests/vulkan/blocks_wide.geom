#version 450
#extension GL_ARB_gpu_shader_int64 : require
// blocks_wide.vert's varyings through a geometry stage: each triangle re-emitted with its input
// vertices' 64-bit values (read as arrays, a block's members too) passed on, so the fragment
// stage (blocks_wide.frag) still finds the provoking vertex's.
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) flat in int64_t a[];
layout(location = 1) flat in i64vec2 b[];
layout(location = 2) flat in u64vec3 c[];
layout(location = 4) in Block { flat i64vec4 d; layout(location = 6) vec2 e; } block[];
layout(location = 0) flat out int64_t a_out;
layout(location = 1) flat out i64vec2 b_out;
layout(location = 2) flat out u64vec3 c_out;
layout(location = 4) out Block { flat i64vec4 d; layout(location = 6) vec2 e; } block_out;
void main() {
    for (int i = 0; i < 3; ++i) {
        gl_Position = gl_in[i].gl_Position;
        a_out = a[i];
        b_out = b[i];
        c_out = c[i];
        block_out.d = block[i].d;
        block_out.e = block[i].e;
        EmitVertex();
    }
    EndPrimitive();
}
