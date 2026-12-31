#version 460
#extension GL_EXT_ray_tracing : require
// The procedural hit group's closest hit: distance, hit kind, attributes.
layout(location = 0) rayPayloadInEXT vec4 payload;
hitAttributeEXT vec2 origin;
void main() { payload = vec4(gl_HitTEXT, float(gl_HitKindEXT), origin.x, origin.y); }
