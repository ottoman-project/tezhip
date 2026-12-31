// The D3D9 scene's shaders (tests/d3d9/tile.h), Shader Model 2: a position and texture coordinate passed
// through, the pixel shader sampling s0 (tile) or tinting by c0 (tint). Explicit registers: vkd3d-compiler
// would choose its own otherwise. Compiled by tests/d3d9/fixtures.sh.
struct VsOut { float4 position : POSITION; float2 uv : TEXCOORD0; };
VsOut vs_main(float3 position : POSITION, float2 uv : TEXCOORD0) {
    VsOut o;
    o.position = float4(position, 1.0);
    o.uv = uv;
    return o;
}
sampler2D tile : register(s0);
float4 ps_main(float2 uv : TEXCOORD0) : COLOR0 { return tex2D(tile, uv); }
float4 tint : register(c0);
float4 ps_tint(float2 uv : TEXCOORD0) : COLOR0 { return float4(tex2D(tile, uv).rgb * tint.rgb, tint.a); }
