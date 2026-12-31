// tests/d3d11/forced.c's compiled stages (tests/d3d11/forced.sh): positions and an attribute from a vertex buffer, and
// the attribute in red. The stages reading SV_Coverage, which vkd3d refuses, are token-written (forced_tokens.py).
struct V { float4 p : SV_Position; float a : ATTR; };

V vs_main(float4 p : POSITION, float a : ATTR) {
    V v;
    v.p = p;
    v.a = a;
    return v;
}

float4 ps_attr(V v) : SV_Target { return float4(v.a, 1, 0, 1); }
