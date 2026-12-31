#version 450
// The tile's vertex stage with its texture coordinates through GLSL's inverse() and
// determinant(), for the tile scene's pixel check: each position goes through M and back
// through inverse(M) for a 4x4, a 3x3 and a 2x2 matrix, and is scaled by determinant ratios
// that are 1 when both functions are right. gl_Position stays the untransformed position:
// were it the result too, the rasterizer would undo any linear error before uv reached the
// fragment stage. The matrices depend on the vertex input, so the compiler cannot fold them,
// and are diagonally dominant, so they are invertible for every position in [-1, 1]. A
// transposed or mis-signed inverse or determinant moves the texture coordinates by whole texels.
layout(location=0) in vec2 position;
layout(location=0) out vec2 uv;
void main() {
    float a = position.x * 0.25, b = position.y * 0.25;
    mat4 m4 = mat4(4.0 + a, 0.5, -1.0, b,
                   1.0, 5.0 - b, 0.25, -0.5,
                   -0.75, a, 6.0, 1.0,
                   0.5, -1.0, 0.125, 3.0 + a);
    mat3 m3 = mat3(3.0 + b, 1.0, -0.5,
                   -1.0, 4.0, a,
                   0.25, -0.75, 5.0 - a);
    mat2 m2 = mat2(2.0 + a, -0.5,
                   0.75, 3.0 - b);
    vec4 p = inverse(m4) * (m4 * vec4(position, 0.0, 1.0));
    vec3 q = inverse(m3) * (m3 * vec3(p.xy, 1.0));
    vec2 r = inverse(m2) * (m2 * q.xy);
    // det(M) det(M^-1) = 1 checks the 4x4 pair; the others check each determinant against
    // a formula of its own: ad - bc, the scalar triple product, and a block 4x4 whose
    // determinant is its 3x3 block's times its corner.
    mat4 block = mat4(vec4(m3[0], 0.0), vec4(m3[1], 0.0), vec4(m3[2], 0.0), vec4(0.0, 0.0, 0.0, 2.0));
    float scale = determinant(m4) * determinant(inverse(m4))
                * determinant(m2) / (m2[0][0] * m2[1][1] - m2[1][0] * m2[0][1])
                * determinant(m3) / dot(m3[0], cross(m3[1], m3[2]))
                * determinant(block) / (2.0 * dot(m3[0], cross(m3[1], m3[2])));
    gl_Position = vec4(position, 0.0, 1.0);
    uv = (r * scale) * 0.5 + 0.5;
}
