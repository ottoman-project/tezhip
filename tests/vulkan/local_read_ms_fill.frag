#version 450
// tests/vulkan/local_read_ms.c: sample `sample` of attachment 0, (sample + 1) / 8 in red.
layout(push_constant) uniform Push { uint sample_index; } push;
layout(location = 0) out vec4 color;
void main() {
    gl_SampleMask[0] = int(1u << push.sample_index);
    color = vec4(float(push.sample_index + 1u) / 8.0, 0.5, 0.25, 1.0);
}
