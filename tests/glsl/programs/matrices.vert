// Matrices: constructors from scalars and vectors, products both ways, component-wise products, indexing.
attribute vec4 position;
uniform mat4 bones[4];
uniform mat2 rotation;
varying vec4 v_color;
void main() {
    mat2 a = mat2(1.0, 2.0, 3.0, 4.0);
    mat3 b = mat3(vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 0.0, 1.0));
    mat4 c = mat4(2.0);
    mat2 d = matrixCompMult(a, rotation) + a * rotation - rotation / 2.0;
    vec2 e = d * vec2(1.0, 0.0) + vec2(0.0, 1.0) * d;
    float f = b[1][1] + c[3][3] + d[0].y;
    mat4 skin = bones[0] * 0.5 + bones[1] * 0.5;
    skin[3] = vec4(e, f, 1.0);
    v_color = vec4(e, f, -a[1][0]);
    gl_Position = skin * position;
}
