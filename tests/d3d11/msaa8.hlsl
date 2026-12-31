// tests/d3d11/msaa8.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/msaa8.sh).

// A quad over the 64x64 target's left part: from x = -1 to the edge at 31.625 pixels (2/16 right of column 31's
// centre), a strip of four vertices.
float4 vs_edge(uint id : SV_VertexID) : SV_Position {
    return float4((id & 1) ? -0.01171875 : -1.0, (id & 2) ? 1.0 : -1.0, 0, 1);
}

float4 ps_white() : SV_Target { return float4(1, 1, 1, 1); }

// A full-target triangle; the sample index over 8 in red (run once a sample, D3D's 0 to 7); the input coverage's
// bit 4 (D3D's sample 4: set in the second half's pass alone); white through an output coverage of samples 4 to 7.
float4 vs_full(uint id : SV_VertexID) : SV_Position {
    return float4((id & 2) ? 3.0 : -1.0, (id & 1) ? 3.0 : -1.0, 0, 1);
}

float4 ps_sample(uint s : SV_SampleIndex) : SV_Target { return float4(s / 8.0, 0, 0, 1); }

// ps_coverage, `float4 ps_coverage(uint c : SV_Coverage) : SV_Target { return float4((c >> 4) & 1, 0, 0, 1); }`, takes an
// input vkd3d's HLSL compiler refuses: tests/d3d11/msaa8_tokens.py writes its tokens, as it does
// ps_raster's (the rasterizer's sample count and positions, which vkd3d lacks).

float4 ps_omask(out uint m : SV_Coverage) : SV_Target {
    m = 0xf0;
    return float4(1, 1, 1, 1);
}

// An 8x texture's samples, read by a pixel at x: x 0-7 sample x of t0 (Texture2DMS) at (20, 20), x 8 its sample
// count over 8 and width over 255, x 10-17 sample x - 10 of t1's D3D layer 1 (Texture2DMSArray), x 18 its layer count
// and sample count over 8. (ps_texpos, the texture's sample_pos, is msaa8_tokens.py's: vkd3d lacks GetSamplePosition.)
Texture2DMS<float4, 8> ms : register(t0);
Texture2DMSArray<float4, 8> msa : register(t1);

float4 ps_read(float4 p : SV_Position) : SV_Target {
    uint x = (uint)p.x;
    if (x < 8) return float4(ms.Load(int2(20, 20), x).r, 0, 0, 1);
    if (x == 8) { uint w, h, n; ms.GetDimensions(w, h, n); return float4(n / 8.0, w / 255.0, 0, 1); }
    if (x >= 10 && x < 18) return float4(msa.Load(int3(20, 20, 1), x - 10).r, 0, 0, 1);
    uint w, h, e, n;
    msa.GetDimensions(w, h, e, n);
    return float4(e / 8.0, n / 8.0, 0, 1);
}
