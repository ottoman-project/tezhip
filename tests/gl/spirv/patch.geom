#version 460 core
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 2) in Surface { vec3 color; float share; } surface[];
layout(location = 0) out vec3 color;
void main() {
    for (int k = 0; k < 3; k++) {
        gl_Position = gl_in[k].gl_Position;
        color = vec3(surface[k].color.rg, surface[k].share);
        EmitVertex();
    }
    EndPrimitive();
}
