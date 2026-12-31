#version 450
// tests/vulkan/local_read.c: reads color attachment 1 (input attachment index 0 by the
// rendering's mapping) and the depth attachment (index 1) at the fragment, after a by-region
// barrier, and writes the color's green and red and the depth to attachment 0.
layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput gbuffer;
layout(input_attachment_index = 1, set = 0, binding = 1) uniform subpassInput depth;
layout(location = 0) out vec4 color;
void main() {
    vec4 value = subpassLoad(gbuffer);
    color = vec4(value.g, value.r, subpassLoad(depth).r, 1.0);
}
