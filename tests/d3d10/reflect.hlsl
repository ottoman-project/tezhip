// The Shader Model 4 vertex shader tests/d3d10/functions.c reflects (D3D10ReflectShader takes Shader Model 4 alone):
// a constant buffer with a structure, an array and defaults, and two inputs and outputs.
struct light
{
    float3 direction;
    float strength;
};

cbuffer frame
{
    float4x4 transform;
    light lights[2];
    float scale = 2.0;
};

void vs_main(float3 position : POSITION, float2 uv : TEXCOORD0, out float4 out_position : SV_Position, out float2 out_uv : TEXCOORD0)
{
    float3 lit = lights[0].direction * lights[0].strength + lights[1].direction * lights[1].strength;
    out_position = mul(transform, float4(position * scale + lit, 1.0));
    out_uv = uv;
}
