// R11G11B10_FLOAT and R10G10B10A2_UINT vertex inputs (tests/d3d11/packed.c): the vertex stage hands both on unchanged
// (flat), and the pixel stage writes them to a float and an unsigned target.
struct vin { float2 p : POSITION; float3 f : FLOATS; uint4 u : UINTS; };
struct vout { float4 p : SV_Position; nointerpolation float4 f : FLOATS; nointerpolation uint4 u : UINTS; };
struct pout { float4 f : SV_Target0; uint4 u : SV_Target1; };

vout vs_main(vin i) {
    vout o;
    o.p = float4(i.p, 0, 1);
    o.f = float4(i.f, 1);
    o.u = i.u;
    return o;
}

pout ps_main(vout i) {
    pout o;
    o.f = i.f;
    o.u = i.u;
    return o;
}
