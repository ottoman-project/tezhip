#version 450
// blocks_narrow.vert's block re-emitted with three-component members between four-component
// ones at locations 1, 3, 6 and 7 (which Metal counts as more of its mesh than a four-component
// member each): the members blocks_in.frag reads keep their locations and values.
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) in Block {
    vec4 a;
    layout(location = 4) flat ivec4 ids;
    vec3 b;
    layout(location = 2) noperspective vec2 c;
} inputs[];
layout(location = 0) out Wide {
    vec4 a;
    vec3 pad1;
    noperspective vec2 c;
    vec3 pad3;
    flat ivec4 ids;
    vec3 b;
    vec4 pad6;
    vec3 pad7;
} wide;
void main() {
    for (int v = 0; v < 3; ++v) {
        gl_Position = gl_in[v].gl_Position;
        wide.a = inputs[v].a;
        wide.pad1 = vec3(-1.0);
        wide.c = inputs[v].c;
        wide.pad3 = vec3(-3.0);
        wide.ids = inputs[v].ids;
        wide.b = inputs[v].b;
        wide.pad6 = vec4(-6.0);
        wide.pad7 = vec3(-7.0);
        EmitVertex();
    }
    EndPrimitive();
}
