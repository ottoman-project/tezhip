// tests/d3d11/stencil_ref.c's stages (tests/d3d11/stencil_ref.sh): a pixel stage choosing its stencil reference
// (SV_StencilRef; OPTIONS2's PSSpecifiedStencilRefSupported).
cbuffer references : register(b0) { uint left; uint right; };

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

struct Chosen { float4 color : SV_Target; uint stencil : SV_StencilRef; };

// Red, its stencil reference the left half's or the right half's.
Chosen ps_ref(float4 p : SV_Position) {
    Chosen o;
    o.color = float4(1, 0, 0, 1);
    o.stencil = p.x < 2 ? left : right;
    return o;
}

float4 ps_green() : SV_Target { return float4(0, 1, 0, 1); }
