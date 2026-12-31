#version 450
// tests/vulkan/blend_cull.c: two 8x8 squares of a 16x16 target's right half, each two triangles of
// vertices 6r to 6r + 5: square 0 at the top, one corner of each triangle with a negative cull
// distance (kept: a primitive is culled only where every vertex is negative), square 1 at the
// bottom, every corner negative (culled).
out gl_PerVertex { vec4 gl_Position; float gl_CullDistance[1]; };
void main() {
    int square = gl_VertexIndex / 6;
    int corner = gl_VertexIndex % 6;
    // (0,0) (1,0) (0,1) and (1,0) (1,1) (0,1) of the square.
    const vec2 corners[6] = vec2[6](vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 0), vec2(1, 1), vec2(0, 1));
    vec2 at = vec2(0.0, float(square) - 1.0) + corners[corner];
    gl_Position = vec4(at, 0.0, 1.0);
    gl_CullDistance[0] = square == 1 || corner == 0 || corner == 3 ? -1.0 : 1.0;
}
