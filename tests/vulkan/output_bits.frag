#version 450
// tests/vulkan/output_bits.c: outputs of another numeric type than their attachments' (undefined in
// Vulkan): floats into an R32G32B32A32 UINT attachment and words into an R32G32B32A32 SFLOAT one,
// whose bits Tezhip keeps. Every value is a normal float, so no move may flush or quiet it.
layout(location = 0) out vec4 floats;
layout(location = 1) out uvec4 words;
void main() {
    floats = uintBitsToFloat(uvec4(0x3fc00000u, 0x40490fdbu, 0xc2f60000u, 0x00800000u));
    words = uvec4(0x3f800000u, 0x12345678u, 0xbf000000u, 0x7f000000u);
}
