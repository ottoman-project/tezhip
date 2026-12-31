#version 460
#extension GL_EXT_ray_tracing : require
// tests/vulkan/ray_trace.c's second closest-hit stage: the hit's distance, custom index, primitive,
// instance and geometry, and hit kind.
layout(location = 0) rayPayloadInEXT vec4 payload;
void main() {
    payload = vec4(gl_HitTEXT, float(gl_InstanceCustomIndexEXT), float(gl_PrimitiveID + 10 * gl_InstanceID + 100 * gl_GeometryIndexEXT),
        float(gl_HitKindEXT));
}
