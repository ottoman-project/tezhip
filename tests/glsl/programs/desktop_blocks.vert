#version 150
// Desktop GLSL 1.50's interface blocks: a named output block (flat, noperspective and centroid members, a struct, an
// array) paired by its block name with an input block of another instance name, a nameless one, and gl_PerVertex
// redeclared as a subset.
struct Surface { vec3 normal; float shine; };
out VertexData {
    vec2 uv;
    flat int id;
    noperspective float depth;
    centroid vec3 tint;
    Surface surface;
    float weights[2];
} vs_out;
out Extra {
    vec4 extra;
};
out gl_PerVertex {
    vec4 gl_Position;
    float gl_ClipDistance[2];
};
in vec4 position;
void main() {
    vs_out.uv = position.xy;
    vs_out.id = gl_VertexID;
    vs_out.depth = position.z;
    vs_out.tint = position.xyz;
    vs_out.surface = Surface(normalize(position.xyz), 4.0);
    vs_out.weights[1] = 0.5;
    vs_out.weights[0] = 0.25;
    extra = position * 2.0;
    gl_ClipDistance[0] = position.x;
    gl_ClipDistance[1] = position.y;
    gl_Position = position;
}
