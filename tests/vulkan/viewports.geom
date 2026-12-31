#version 450
// Each of four invocations draws its input triangle into viewport gl_InvocationID, tagged by push
// constant 0.
layout(triangles, invocations = 4) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) flat out uint gtag;
layout(push_constant) uniform Push { uint tag; } push;
void main() {
    for (int i = 0; i < 3; ++i) {
        gl_Position = gl_in[i].gl_Position;
        gl_ViewportIndex = gl_InvocationID;
        gtag = push.tag;
        EmitVertex();
    }
}
