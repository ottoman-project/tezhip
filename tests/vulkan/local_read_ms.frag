#version 450
// tests/vulkan/local_read_ms.c: reads every sample of multisampled attachment 0 (input
// attachment index 0) and writes their reds to attachment 1.
layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInputMS samples;
layout(location = 1) out vec4 color;
void main() {
    color = vec4(subpassLoad(samples, 0).r, subpassLoad(samples, 1).r, subpassLoad(samples, 2).r, subpassLoad(samples, 3).r);
}
