#version 150
// Each point expanded to a quad of two triangles: an input block array and a plain input array, gl_in[]'s position
// and point size, a sampler read at an explicit level, a uniform block all three stages share, an output block and
// outputs written before each EmitVertex, from a function.
layout(points) in;
layout(triangle_strip, max_vertices = 4) out;
in VertexData { vec4 color; float scale; } v[];
in vec2 v_center[];
out vec2 corner;
out FragmentData { vec4 color; } f;
uniform sampler2D ramp;
layout(std140) uniform Shared { mat4 view; vec4 fade; };
void corner_at(vec2 at) {
    corner = at;
    f.color = v[0].color * textureLod(ramp, v_center[0], 0.0);
    gl_Position = gl_in[0].gl_Position + vec4(at * v[0].scale * gl_in[0].gl_PointSize, 0.0, 0.0) * fade.w;
    EmitVertex();
}
void main() {
    corner_at(vec2(-1.0, -1.0));
    corner_at(vec2(1.0, -1.0));
    corner_at(vec2(-1.0, 1.0));
    corner_at(vec2(1.0, 1.0));
    EndPrimitive();
}
