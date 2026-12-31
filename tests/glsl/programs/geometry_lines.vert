#version 330
// Lines with adjacency in, points out: flat and no-perspective outputs, clip distances a geometry stage reads.
layout(location = 0) in vec3 position;
layout(location = 2) in int id;
out vec3 v_normal;
flat out int v_id;
noperspective out float v_depth;
uniform mat4 transform;
void main() {
    v_normal = normalize(position);
    v_id = id;
    v_depth = position.z;
    gl_Position = transform * vec4(position, 1.0);
    gl_ClipDistance[0] = position.x;
    gl_ClipDistance[1] = -position.x;
}
