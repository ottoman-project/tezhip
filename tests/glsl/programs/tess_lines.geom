#version 320 es
layout(lines) in;
layout(points, max_vertices = 2) out;
in vec2 place[];
out vec2 seen;
void main() {
    for (int i = 0; i < gl_in.length(); ++i) { gl_Position = gl_in[i].gl_Position; seen = place[i]; EmitVertex(); }
}
