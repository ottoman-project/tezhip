#version 460
#extension GL_EXT_ray_tracing : require
// The triangle hit group's closest hit: distance, custom index, barycentrics.
layout(location = 0) rayPayloadInEXT vec4 payload;
hitAttributeEXT vec2 barycentrics;
void main() { payload = vec4(gl_HitTEXT, float(gl_InstanceCustomIndexEXT), barycentrics.x, barycentrics.y); }
