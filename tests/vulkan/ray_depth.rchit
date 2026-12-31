#version 460
#extension GL_EXT_ray_tracing : require
// tests/vulkan/ray_depth.c's closest-hit stage: on the far quad (custom index 7) its distance and
// index; on the near quads its distance and index and what a second ray, from its hit along +z,
// finds (the far quad's distance and index, its own closest hit run a level deeper).
layout(set = 0, binding = 0) uniform accelerationStructureEXT scene;
layout(location = 0) rayPayloadInEXT vec4 incoming;
layout(location = 1) rayPayloadEXT vec4 secondary;
void main() {
    if (gl_InstanceCustomIndexEXT == 7) { incoming = vec4(gl_HitTEXT, 7.0, 0.0, 0.0); return; }
    secondary = vec4(-1.0);
    vec3 p = gl_WorldRayOriginEXT + gl_WorldRayDirectionEXT * gl_HitTEXT;
    traceRayEXT(scene, gl_RayFlagsNoneEXT, 0xff, 0, 0, 0, p, 0.001, vec3(0.0, 0.0, 1.0), 10.0, 1);
    incoming = vec4(gl_HitTEXT, float(gl_InstanceCustomIndexEXT), secondary.x, secondary.y);
}
