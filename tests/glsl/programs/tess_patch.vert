#version 310 es
#extension GL_EXT_shader_io_blocks : require
in vec4 position;
in vec3 tint;
out vec3 v_tint;
out VertexData { vec2 uv; flat int id; } v_out;
uniform mat4 transform;
void main() {
    gl_Position = transform * position;
    v_tint = tint;
    v_out.uv = position.xy;
    v_out.id = gl_VertexID;
}
