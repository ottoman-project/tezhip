#version 450
// demote.frag with GLSL's own discard (checked by tests/vulkan/demote.c in demote mode). Compiled for
// Vulkan 1.3 (discard_spirv16.frag.spv, SPIR-V 1.6), glslang emits discard as
// OpDemoteToHelperInvocation, so odd columns demote and demote.frag's expectations hold, the helper
// reads through gl_HelperInvocation alone (which SPIR-V 1.6 decorates Volatile). Compiled for 1.2,
// discard is OpKill, and the derivatives through the killed neighbours are undefined (the control).
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) buffer Results { uint count; uint helpers; uint stores[256]; } results;
void main() {
    uvec2 p = uvec2(gl_FragCoord.xy);
    if ((p.x & 1u) != 0u) discard;
    float d = dFdxFine(gl_FragCoord.x * gl_FragCoord.x);
    atomicAdd(results.count, 1u);
    if (gl_HelperInvocation) atomicAdd(results.helpers, 1u);
    results.stores[p.y * 16u + p.x] = 1u + (gl_HelperInvocation ? 6u : 0u);
    color = vec4(d, 1.0, 0.0, 1.0);
}
