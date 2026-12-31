#version 450
#extension GL_EXT_terminate_invocation : require
// Termination (checked by tests/vulkan/demote.c): odd columns terminate; the rest count
// themselves, store 1 and write what demote.frag's derivative gives (2x + 2 at even column x).
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) buffer Results { uint count; uint helpers; uint stores[256]; } results;
void main() {
    uvec2 p = uvec2(gl_FragCoord.xy);
    if ((p.x & 1u) != 0u) terminateInvocation;
    atomicAdd(results.count, 1u);
    results.stores[p.y * 16u + p.x] = 1u;
    color = vec4(2.0 * float(p.x) + 2.0, 1.0, 0.0, 1.0);
}
