#version 150
// A vertex stage before a geometry stage: its outputs (a block among them) read as arrays there, gl_PointSize read
// through gl_in[], gl_Position as GL's clip space has it (the geometry stage's EmitVertex remaps z).
in vec4 position;
in float size;
in vec4 tint;
out VertexData { vec4 color; float scale; } o;
out vec2 v_center;
layout(std140) uniform Shared { mat4 view; vec4 fade; };
void main() {
    o.color = tint * fade;
    o.scale = size * 0.5;
    v_center = position.xy;
    gl_PointSize = size;
    gl_Position = view * position;
}
