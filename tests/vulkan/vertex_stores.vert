#version 450
// Each vertex counts itself and writes its index's value into a storage buffer
// (vertexPipelineStoresAndAtomics), then draws its corner of a full-target triangle.
layout(set = 0, binding = 0) buffer Results { uint count; uint values[]; } results;
void main() {
    atomicAdd(results.count, 1u);
    results.values[gl_InstanceIndex * 3 + gl_VertexIndex] = uint(gl_VertexIndex) * 3u + uint(gl_InstanceIndex) * 100u + 1u;
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
