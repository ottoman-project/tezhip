#version 450
// Subpass 2 of tests/vulkan/subpass.c with TEZHIP_INPUT_ARRAY: subpass_combine.frag with albedo
// and factor as one array of two input attachments (attachment indices 0 and 1).
layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput colors[2];
layout(input_attachment_index = 2, set = 0, binding = 1) uniform subpassInput depth;
layout(input_attachment_index = 3, set = 0, binding = 2) uniform subpassInputMS coverage;
layout(location = 0) out vec4 color;
void main() {
    vec4 a = subpassLoad(colors[0]);
    float mean = 0.0;
    for (int i = 0; i < 4; ++i) mean += subpassLoad(coverage, i).r;
    color = vec4(a.r * subpassLoad(colors[1]).r, subpassLoad(depth).r, mean / 4.0, a.g);
}
