#version 450
// Each point, by each of two invocations, a quad (a four-vertex strip) push.half_size across
// into layer gl_InvocationID, tagged by its point and invocation, with its own primitive id.
layout(points, invocations = 2) in;
layout(triangle_strip, max_vertices = 4) out;
layout(location = 0) flat in uint vtag[];
layout(location = 0) flat out uint gtag;
layout(push_constant) uniform Push { float scale; float half_size; } push;
void main() {
    vec4 c = gl_in[0].gl_Position;
    float h = push.half_size;
    vec2 corners[4] = vec2[4](vec2(-h, -h), vec2(h, -h), vec2(-h, h), vec2(h, h));
    for (int k = 0; k < 4; ++k) {
        gl_Position = vec4(c.xy + corners[k], c.z, c.w);
        gtag = vtag[0] * 10u + uint(gl_InvocationID);
        gl_Layer = gl_InvocationID;
        gl_PrimitiveID = gl_PrimitiveIDIn * 2 + gl_InvocationID;
        EmitVertex();
    }
    EndPrimitive();
}
