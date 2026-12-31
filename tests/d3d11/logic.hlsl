// tests/d3d11/logic.c's stages (tests/d3d11/logic.sh): a full-target triangle whose pixel stage writes a constant
// buffer's integers to four targets.
cbuffer values : register(b0) { uint4 a; int4 b; uint4 e; uint4 f; };

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

struct Targets { uint4 o0 : SV_Target0; int4 o1 : SV_Target1; uint4 o2 : SV_Target2; uint2 o3 : SV_Target3; };

Targets ps_main() {
    Targets t;
    t.o0 = a;
    t.o1 = b;
    t.o2 = e;
    t.o3 = f.xy;
    return t;
}
