#version 450
// tests/vulkan/msaa_int.c: msaa_int.frag's colour as a signed output, written into the test's
// unsigned (RGBA8_UINT) attachments. Vulkan leaves values of another numeric type undefined;
// Metal refuses the pipeline, so Tezhip compiles this output as the attachment's kind, its
// values converted (here the same).
layout(location = 0) out ivec4 result;
void main() { result = ivec4(10, 20, 30, 40); }
