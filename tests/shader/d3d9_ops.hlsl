// Rumi's Direct3D 9 front end (tests/shader/d3d9_layout.py): Shader Model 2 operations beyond the scene's,
// compiled by tests/d3d9/fixtures.sh with vkd3d-compiler. The vertex shader multiplies by a matrix (four
// constant rows), indexes a constant array relatively (a0), and uses def'd literals; the pixel shader
// compares (cmp), interpolates, saturates, normalizes and takes powers and fractions.
float4x4 transform : register(c0);
float4 palette[8] : register(c4);
struct VsOut { float4 position : POSITION; float4 color : COLOR0; float3 normal : TEXCOORD1; };
VsOut vs_main(float4 position : POSITION, float3 normal : NORMAL, float index : BLENDINDICES) {
    VsOut o;
    o.position = mul(position, transform);
    o.color = palette[(int)index] * 0.5 + 0.25;
    o.normal = normal;
    return o;
}
float4 ps_main(float4 color : COLOR0, float3 normal : TEXCOORD1) : COLOR0 {
    float3 n = normalize(normal);
    float shade = saturate(dot(n, float3(0.0, 0.0, 1.0)));
    float4 mixed = lerp(color, float4(n, 1.0), shade);
    float4 picked = color.r > 0.5 ? mixed : float4(pow(abs(color.g), 2.0), frac(color.b * 4.0), max(color.r, 0.25), 1.0);
    return picked;
}
