#version 450
// Each triangle through unchanged, into layer 2, tagged 100 plus its input primitive.
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) in vec4 shade[];
layout(location = 0) flat out uint gtag;
void main() {
    for (int k = 0; k < 3; ++k) {
        gl_Position = gl_in[k].gl_Position;
        gtag = 100u + uint(gl_PrimitiveIDIn) + uint(shade[0].y) * 1000u;
        gl_Layer = 2;
        gl_PrimitiveID = 5;
        EmitVertex();
    }
}
