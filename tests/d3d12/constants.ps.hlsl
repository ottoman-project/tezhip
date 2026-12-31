// A color from root constants: b0 is a root signature's 32-bit constants, read as a whole vector
// and as a scalar.
cbuffer constants : register(b0)
{
    float4 color;
    uint alpha_bits;
};

float4 main() : SV_Target
{
    return float4(color.rgb, asfloat(alpha_bits));
}
