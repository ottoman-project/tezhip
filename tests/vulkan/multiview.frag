#version 450
#extension GL_EXT_multiview : require
// tests/vulkan/multiview.c: the vertex colour, its alpha the view the fragment stage reads.
layout(location = 0) in vec4 color;
layout(location = 0) out vec4 result;
void main() { result = vec4(color.rgb, float(gl_ViewIndex + 1) / 4.0); }
