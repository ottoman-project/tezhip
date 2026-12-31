// Colour outputs as their targets take them (tests/d3d11/kinds.c): a full-target triangle, and pixel stages writing
// a constant colour as floats, as unsigned and as signed integers, and to two targets at once.
cbuffer draw : register(b0) {
    float4 colour;
    uint4 bits;
};

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 ps_float() : SV_Target { return colour; }

uint4 ps_uint() : SV_Target { return bits; }

int4 ps_int() : SV_Target { return int4(bits); }

struct two { float4 a : SV_Target0; float4 b : SV_Target1; };
two ps_two() {
    two o;
    o.a = colour;
    o.b = colour.wzyx;
    return o;
}
