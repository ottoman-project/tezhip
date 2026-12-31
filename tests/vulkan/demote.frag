#version 450
#extension GL_EXT_demote_to_helper_invocation : require
// Demotion (checked by tests/vulkan/demote.c): odd columns demote; the rest take a fine x
// derivative of x squared, which needs their demoted neighbours to go on as helpers, count
// themselves, and store whether either helper read (helperInvocationEXT, gl_HelperInvocation)
// says so. The demoted invocations' stores, atomics and outputs must have no effect.
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) buffer Results { uint count; uint helpers; uint stores[256]; } results;
void main() {
    uvec2 p = uvec2(gl_FragCoord.xy);
    if ((p.x & 1u) != 0u) demote;
    float d = dFdxFine(gl_FragCoord.x * gl_FragCoord.x);
    atomicAdd(results.count, 1u);
    if (helperInvocationEXT()) atomicAdd(results.helpers, 1u);
    results.stores[p.y * 16u + p.x] = 1u + (helperInvocationEXT() ? 2u : 0u) + (gl_HelperInvocation ? 4u : 0u);
    color = vec4(d, 1.0, 0.0, 1.0);
}
