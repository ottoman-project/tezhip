#version 330
flat in int g_id;
noperspective in float g_depth;
layout(location = 0) out vec4 color;
void main() {
    color = vec4(float(g_id), g_depth, float(gl_PrimitiveID), 1.0);
}
