#version 330
// lines_adjacency's four vertices (gl_in.length()), points out with gl_PointSize, gl_ClipDistance passed on, the
// primitive's id and layer, and a strip ended per vertex.
layout(lines_adjacency) in;
layout(points, max_vertices = 4) out;
in vec3 v_normal[];
flat in int v_id[];
noperspective in float v_depth[];
flat out int g_id;
noperspective out float g_depth;
uniform float spread;
void main() {
    for (int i = 0; i < gl_in.length(); ++i) {
        g_id = v_id[i] * 4 + i;
        g_depth = v_depth[i];
        gl_Position = gl_in[i].gl_Position + vec4(v_normal[i] * spread, 0.0);
        gl_PointSize = 2.0 + float(i);
        gl_ClipDistance[0] = gl_in[i].gl_ClipDistance[0];
        gl_ClipDistance[1] = gl_in[i].gl_ClipDistance[1];
        gl_PrimitiveID = gl_PrimitiveIDIn;
        gl_Layer = 1;
        EmitVertex();
        EndPrimitive();
    }
}
