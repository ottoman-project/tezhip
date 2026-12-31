#version 450
#extension GL_EXT_multiview : require
// tests/vulkan/multiview.c: a quad per view, its horizontal span set by the view (view v
// covers columns 8v to 8v + 23 of 32), its colour by the view and the instance.
layout(location = 0) out vec4 color;
layout(push_constant) uniform Push { vec4 tint; } push;
void main() {
    vec2 corner = vec2(gl_VertexIndex & 1, (gl_VertexIndex >> 1) & 1);
    float left = float(gl_ViewIndex) * 0.5 - 1.0;
    gl_Position = vec4(left + corner.x * 1.5, corner.y * 2.0 - 1.0, 0.5, 1.0);
    color = vec4(float(gl_ViewIndex + 1) / 4.0, float(gl_InstanceIndex + 1) / 4.0, push.tint.b, 1.0);
}
