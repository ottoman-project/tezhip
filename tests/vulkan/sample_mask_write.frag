#version 450
// tests/vulkan/sample_mask.c: red and green, also writing the sample mask 0b0110. (Its coverage
// input is not checked: where a fragment stage writes the sample mask, Apple GPUs report partial
// coverage at some fully covered pixels, on Tezhip's targets and MoltenVK alike.)
layout(location = 0) out vec4 color;
void main() {
    color = vec4(1.0, 1.0, 0.0, 1.0);
    gl_SampleMask[0] = 6;
}
