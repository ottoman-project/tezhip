#version 450
// As blocks_out.vert, with separate outputs.
layout(location = 0) out vec4 a;
layout(location = 4) flat out ivec2 ids;
layout(location = 5) out vec2 b;
layout(location = 2) noperspective out float c;
void main() {
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    a = vec4(1.0, 2.0, 3.0, 4.0);
    ids = ivec2(10 * gl_VertexIndex + 1, 100);
    b = vec2(5.0, 6.0);
    c = 7.0;
}
