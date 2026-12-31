#define TintRoot "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)," \
    "DescriptorTable(SRV(t0), visibility=SHADER_VISIBILITY_PIXEL)," \
    "DescriptorTable(Sampler(s0), visibility=SHADER_VISIBILITY_PIXEL)," \
    "DescriptorTable(CBV(b0), visibility=SHADER_VISIBILITY_PIXEL)"
// The push and dynamic scenes (D3D12): the material as root constants (eight values), or as a
// root CBV, each set per draw at the same parameter.
#define TintPushRoot "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)," \
    "DescriptorTable(SRV(t0), visibility=SHADER_VISIBILITY_PIXEL)," \
    "DescriptorTable(Sampler(s0), visibility=SHADER_VISIBILITY_PIXEL)," \
    "RootConstants(num32BitConstants=8, b0, visibility=SHADER_VISIBILITY_PIXEL)"
#define TintDynamicRoot "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)," \
    "DescriptorTable(SRV(t0), visibility=SHADER_VISIBILITY_PIXEL)," \
    "DescriptorTable(Sampler(s0), visibility=SHADER_VISIBILITY_PIXEL)," \
    "CBV(b0, visibility=SHADER_VISIBILITY_PIXEL)"
