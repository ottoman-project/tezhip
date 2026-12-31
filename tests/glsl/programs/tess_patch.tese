#version 310 es
#extension GL_EXT_tessellation_shader : require
layout(triangles, fractional_odd_spacing, cw) in;
in vec3 c_tint[];
in ControlData { vec2 uv; float weights[2]; } c_in[];
patch in vec4 p_middle;
patch in PatchData { float sum; mat2 turn; } p_data;
out vec3 color;
void main() {
    vec3 c = gl_TessCoord;
    gl_Position = c.x * gl_in[0].gl_Position + c.y * gl_in[1].gl_Position + c.z * gl_in[2].gl_Position + 0.1 * p_middle;
    color = c.x * c_tint[0] + c.y * c_tint[1] + c.z * c_tint[2];
    color.xy += p_data.turn * (c_in[0].uv * c_in[1].weights[1]) * p_data.sum * gl_TessLevelOuter[0] * float(gl_PatchVerticesIn);
}
