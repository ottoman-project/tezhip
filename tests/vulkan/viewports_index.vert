#version 450
#extension GL_ARB_shader_viewport_layer_array : require
// A triangle over the whole viewport, sent by the vertex stage to viewport gl_InstanceIndex
// (VK_EXT_shader_viewport_index_layer), tagged 300.
layout(location = 0) flat out uint gtag;
void main() {
    vec2 corners[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    gl_Position = vec4(corners[gl_VertexIndex], 0.0, 1.0);
    gl_ViewportIndex = gl_InstanceIndex;
    gtag = 300u;
}
