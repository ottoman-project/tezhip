// OMSetBlendState's sample mask (tests/d3d11/sample_mask.c): a pixel stage writing 1, and one writing SV_Coverage too.

float4 vs_main(uint id : SV_VertexID) : SV_Position { return float4(id == 2 ? 3.0 : -1.0, id == 1 ? 3.0 : -1.0, 0.5, 1); }

float4 ps_one() : SV_Target { return 1; }

float4 ps_coverage(out uint coverage : SV_Coverage) : SV_Target {
    coverage = 0x6;
    return 1;
}
