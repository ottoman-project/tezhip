// tests/d3d12/conservative.c's stages (tests/d3d12/conservative_dxil.py): positions and an attribute from a vertex buffer;
// the attribute in red; the coverage input's samples counted in red.
struct V { float4 p : SV_Position; float a : ATTR; };

V vs_main(float4 p : POSITION, float a : ATTR) {
    V v;
    v.p = p;
    v.a = a;
    return v;
}

float4 ps_attr(V v) : SV_Target { return float4(v.a, 1, 0, 1); }

float4 ps_cover(V v, uint c : SV_Coverage) : SV_Target { return float4(countbits(c), 1, 0, 1); }
