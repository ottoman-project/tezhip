// Matrices constructed from matrices: same size, larger (identity beyond) and smaller (dEQP-GLES2 conversions.matrix_to_matrix).
attribute highp vec4 a_position;
attribute mat4 in0;
attribute mat2 in1;
varying mat4 out0;
varying mat3 out1;
void main() { out0 = mat4(in0); out1 = mat3(in1) + mat3(mat2(in0)); gl_Position = a_position; }
