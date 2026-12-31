#version 450
#extension GL_EXT_mesh_shader : require
// A mesh stage's vertex tag (flat, its primitive's first vertex's), primitive tag and primitive id.
layout(location = 0) flat in uint vtag;
layout(location = 1) perprimitiveEXT flat in uint ptag;
layout(location = 0) out uvec4 color;
void main() { color = uvec4(vtag, ptag, uint(gl_PrimitiveID), 7u); }
