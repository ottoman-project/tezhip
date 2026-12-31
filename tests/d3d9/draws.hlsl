// Tezhip's Direct3D 9 draw tests (tests/d3d9/draws.c): positions scaled and offset by vertex shader constants,
// colors tinted by a pixel shader constant. Compiled by tests/d3d9/fixtures.sh.
float4 scale : register(c0);
float4 offset : register(c1);
float4 tint : register(c0);
struct VsOut { float4 position : POSITION; float4 color : COLOR0; };
VsOut vs_main(float4 position : POSITION, float4 color : COLOR0) {
    VsOut o;
    o.position = position * scale + offset;
    o.color = color;
    return o;
}
float4 ps_main(float4 color : COLOR0) : COLOR0 { return color * tint; }
// Two colour outputs (tests/d3d9/alpha.c's multiple render targets): the colour, and its complement.
struct TwoOut { float4 first : COLOR0; float4 second : COLOR1; };
TwoOut ps_two(float4 color : COLOR0) { TwoOut o; o.first = color; o.second = 1 - color; return o; }
// A vertex texture (tests/d3d9/alpha.c): the colour fetched from s0 (D3DVERTEXTEXTURESAMPLER0) by tex2Dlod, vs_3_0.
sampler2D fetched : register(s0);
VsOut vs_fetch(float4 position : POSITION) {
    VsOut o;
    o.position = position;
    o.color = tex2Dlod(fetched, float4(0.5, 0.5, 0, 0));
    return o;
}
