#version 450
// Subpass 2 of tests/vulkan/subpass.c: combines its input attachments. Red is albedo's red
// times the factor's, green the depth, blue the mean of the multisampled attachment's four
// samples' red, alpha albedo's green.
layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput albedo;
layout(input_attachment_index = 1, set = 0, binding = 1) uniform subpassInput factor;
layout(input_attachment_index = 2, set = 0, binding = 2) uniform subpassInput depth;
layout(input_attachment_index = 3, set = 0, binding = 3) uniform subpassInputMS coverage;
layout(location = 0) out vec4 color;
void main() {
    vec4 a = subpassLoad(albedo);
    float mean = 0.0;
    for (int i = 0; i < 4; ++i) mean += subpassLoad(coverage, i).r;
    color = vec4(a.r * subpassLoad(factor).r, subpassLoad(depth).r, mean / 4.0, a.g);
}
