#version 150
struct Surface { vec3 normal; float shine; };
in VertexData {
    vec2 uv;
    flat int id;
    noperspective float depth;
    vec3 tint;
    Surface surface;
    float weights[2];
} fs_in;
in Extra {
    vec4 extra;
};
out vec4 color;
void main() {
    color = vec4(fs_in.uv, fs_in.depth + float(fs_in.id), fs_in.weights[1]) + vec4(fs_in.tint * fs_in.surface.normal, fs_in.surface.shine) + extra;
}
