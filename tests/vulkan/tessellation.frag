#version 450
// The tag and the primitive id (the evaluation stage's patch). glslang declares the Geometry
// capability for gl_PrimitiveID, which needs geometryShader; tessellation.frag.spv declares
// Tessellation instead, which Vulkan also allows for it (spirv-dis, the capability replaced,
// spirv-as).
layout(location = 0) flat in uint ftag;
layout(location = 0) out uvec4 color;
void main() { color = uvec4(ftag, uint(gl_PrimitiveID), 7u, 1u); }
