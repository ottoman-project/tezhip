// The d3d10fx scene's effect (tests/d3d10/scene.c with TEZHIP_SCENE_EFFECT; fx_4_0, compiled by shaders.sh): the tint
// scene's programs (tests/scene/tile.hlsl and tint.hlsl) and states, drawn through a pass whose tint and tile the
// client sets before each Apply.
Texture2D tile;
SamplerState nearestSampler { Filter = MIN_MAG_MIP_POINT; AddressU = CLAMP; AddressV = CLAMP; AddressW = CLAMP; MaxLOD = 1; };
cbuffer Material { float4 reserved; float4 tint; };
RasterizerState scissored { CullMode = NONE; ScissorEnable = TRUE; };

struct Varying { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Varying vs(float2 p : POSITION) {
    Varying v;
    v.position = float4(p.x, -p.y, 0, 1);
    v.uv = p * 0.5 + 0.5;
    return v;
}
float4 ps(Varying v) : SV_Target0 { return tile.Sample(nearestSampler, v.uv) * tint; }

technique10 tinted
{
    pass p0
    {
        SetVertexShader(CompileShader(vs_4_0, vs()));
        SetPixelShader(CompileShader(ps_4_0, ps()));
        SetGeometryShader(NULL);
        SetRasterizerState(scissored);
    }
}
