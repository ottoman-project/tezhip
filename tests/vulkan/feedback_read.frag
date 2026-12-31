#version 450
// tests/vulkan/feedback.c: reads the attachment it renders to (a feedback loop) at the fragment,
// after a self-dependency, and writes its green, red and blue plus 0.125.
layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput current;
layout(location = 0) out vec4 color;
void main() {
    vec4 value = subpassLoad(current);
    color = vec4(value.g, value.r, value.b + 0.125, 1.0);
}
