#version 300 es
// GLSL ES 3.00's builtin functions and variables, outside textures.
layout(location = 0) in vec4 position;
uniform mat2x3 shape;
uniform mat4x3 wide;
uniform ivec3 ints;
uniform uvec2 uints;
out vec4 v_values;
flat out int v_index;
void main() {
    ivec3 i = clamp(abs(ints) * sign(ints), -4, 9) + min(ints, ivec3(2)) - max(ints, 1);
    uvec2 u = clamp(uints, 3u, 40u) + min(uints, uvec2(9u)) + max(uints, 2u);
    vec3 m = mix(position.xyz, position.zyx, bvec3(true, false, i.x > 0));
    vec4 whole;
    vec4 fraction = modf(position * 3.5, whole);
    vec4 rounded = trunc(position) + round(position) + roundEven(position) + sinh(position) + cosh(position) + tanh(position);
    vec4 inverses = asinh(position) + acosh(position + 2.0) + atanh(position * 0.5);
    bvec4 odd = bvec4(isnan(position.xy), isinf(position.zw));
    int bits = floatBitsToInt(position.x) + int(floatBitsToUint(position.y) >> 9);
    float back = intBitsToFloat(bits) + uintBitsToFloat(uints.x);
    uint packed = packSnorm2x16(position.xy) ^ packUnorm2x16(position.zw) ^ packHalf2x16(position.xz);
    vec2 unpacked = unpackSnorm2x16(packed) + unpackUnorm2x16(packed) + unpackHalf2x16(packed);
    mat3x2 flipped = transpose(shape);
    mat2 square = flipped * shape;
    mat3 outer = outerProduct(position.xyz, m);
    mat3 undone = inverse(outer + mat3(1.0));
    float d = determinant(square) + determinant(undone) + determinant(mat4(position, position.yzwx, position.zwxy, vec4(1.0)));
    vec3 product = wide * position + shape * flipped[1] + matrixCompMult(shape, shape)[0];
    v_values = vec4(m + product, d) + fraction + whole + rounded + inverses + vec4(odd) + vec4(back, unpacked, float(u.x + u.y));
    v_index = gl_VertexID * 4 + gl_InstanceID + i.y;
    gl_Position = position;
}
