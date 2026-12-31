#version 310 es
#extension GL_EXT_tessellation_shader : require
#extension GL_EXT_primitive_bounding_box : require
layout(vertices = 3) out;
in vec3 v_tint[];
in VertexData { vec2 uv; flat int id; } v_in[];
out vec3 c_tint[];
out ControlData { vec2 uv; float weights[2]; } c_out[];
patch out vec4 p_middle;
patch out PatchData { float sum; mat2 turn; } p_data;
out float c_shared[];
uniform float level;
void main() {
    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;
    c_tint[gl_InvocationID] = v_tint[gl_InvocationID];
    c_out[gl_InvocationID].uv = v_in[gl_InvocationID].uv;
    c_out[gl_InvocationID].weights[0] = float(v_in[gl_InvocationID].id);
    c_out[gl_InvocationID].weights[1] = float(gl_PatchVerticesIn + gl_in.length());
    c_shared[gl_InvocationID] = float(gl_PrimitiveID);
    barrier();
    if (gl_InvocationID == 0) {
        p_middle = (gl_in[0].gl_Position + gl_in[1].gl_Position + gl_in[2].gl_Position) / 3.0;
        p_data.sum = c_shared[1] + c_shared[2];
        p_data.turn = mat2(1.0, 2.0, 3.0, 4.0);
        gl_TessLevelOuter[0] = level;
        gl_TessLevelOuter[1] = level;
        gl_TessLevelOuter[2] = level;
        gl_TessLevelInner[0] = level;
        gl_BoundingBoxEXT[0] = vec4(-1.0);
        gl_BoundingBoxEXT[1] = vec4(1.0);
    }
}
