#version 450
// tests/vulkan/msaa_int.c: a triangle over the top-left half, then (with instance 1) a
// fullscreen triangle for the pass reading the samples.
void main() {
    vec2 half_[3] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(-1, 1));
    vec2 whole[3] = vec2[](vec2(-1, -1), vec2(3, -1), vec2(-1, 3));
    gl_Position = vec4(gl_InstanceIndex == 0 ? half_[gl_VertexIndex] : whole[gl_VertexIndex], 0.5, 1.0);
}
