// Lighting: struct uniforms in arrays, a normal matrix, vec3 varyings.
attribute vec3 position;
attribute vec3 normal;
uniform mat4 model_view_projection;
uniform mat3 normal_matrix;
varying vec3 v_normal;
varying vec3 v_position;
void main() {
    v_normal = normalize(normal_matrix * normal);
    v_position = position;
    gl_Position = model_view_projection * vec4(position, 1.0);
}
