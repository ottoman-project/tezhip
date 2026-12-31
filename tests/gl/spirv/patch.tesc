#version 460 core
layout(vertices = 4) out;
layout(constant_id = 0) const float level = 1.0;
layout(location = 0) in vec3 color[];
layout(location = 0) out vec3 passed[];
layout(location = 4) patch out vec4 share;
void main() {
    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;
    passed[gl_InvocationID] = color[gl_InvocationID];
    if (gl_InvocationID == 0) {
        for (int k = 0; k < 4; k++) gl_TessLevelOuter[k] = level;
        gl_TessLevelInner[0] = level;
        gl_TessLevelInner[1] = level;
        share = vec4(0.25);
    }
}
