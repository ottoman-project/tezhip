#version 460
#extension GL_EXT_ray_tracing : require
// tests/vulkan/ray_trace.c's miss stage: its ray's origin and maximum.
layout(location = 0) rayPayloadInEXT vec4 payload;
void main() { payload = vec4(0.0, gl_WorldRayOriginEXT.x, gl_RayTmaxEXT, 77.0); }
