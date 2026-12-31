#version 460
// Each vertex becomes a point at its own pixel of a 16x16 target, at slot
// call * 32 + DrawIndex * 8 + (InstanceIndex - BaseInstance) * 4 + (VertexIndex - BaseVertex) % 4,
// and passes its BaseVertex, BaseInstance, DrawIndex and both indices on.
layout(push_constant) uniform Call { uint call; } p;
layout(location = 0) flat out uvec4 values;
void main() {
    uint vertex = uint(gl_VertexIndex - gl_BaseVertex) & 3u;
    uint instance = uint(gl_InstanceIndex - gl_BaseInstance);
    uint slot = p.call * 32u + uint(gl_DrawID) * 8u + instance * 4u + vertex;
    vec2 pixel = vec2(float(slot % 16u), float(slot / 16u)) + 0.5;
    gl_Position = vec4(pixel / 8.0 - 1.0, 0.0, 1.0);
    gl_PointSize = 1.0;
    values = uvec4(uint(gl_BaseVertex), uint(gl_BaseInstance), uint(gl_DrawID),
        (uint(gl_VertexIndex) & 0xffffu) | (uint(gl_InstanceIndex) << 16));
}
