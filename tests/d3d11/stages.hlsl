// tests/d3d11/stages.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/stages.sh).

// Vertex vid of instance iid lands on pixel (vid, iid + row) of an 8x8 target.
cbuffer VertexConstants : register(b1) { float4 scale; };

struct Input {
    float3 position : POSITION;
    float4 color : COLOR;
    int2 offset : OFFSET;
    uint vid : SV_VertexID;
    uint iid : SV_InstanceID;
};

struct Varyings {
    float4 position : SV_Position;
    nointerpolation float4 data : DATA;
    nointerpolation float4 color : COLOR;
};

Varyings vs_points(Input i) {
    Varyings o;
    o.position = float4((i.vid + 0.5) / 4.0 - 1.0, 1.0 - (i.iid + scale.y + 0.5) / 4.0, 0, 1);
    o.data = float4(i.vid, i.iid, i.position.z, i.offset.x * 100 + i.offset.y) * scale.x;
    o.color = i.color;
    return o;
}

// Positions straight from the buffer, its z the value written.
Varyings vs_plain(float3 position : POSITION) {
    Varyings o;
    o.position = float4(position.xy, 0, 1);
    o.data = position.zzzz;
    o.color = 0;
    return o;
}

float4 ps_data(Varyings i) : SV_Target { return i.data; }
float4 ps_color(Varyings i) : SV_Target { return i.color; }

cbuffer A : register(b0) { float4 a; };
cbuffer B : register(b2) { float4 b; };
cbuffer C : register(b5) { float4 c; };

float4 ps_constants(Varyings i) : SV_Target { return float4(a.x, b.x, c.x, i.data.x); }

Texture2D<float4> t0 : register(t0);
Texture2D<float4> t3 : register(t3);
Texture2D<float4> t7 : register(t7);
SamplerState s0 : register(s0);
SamplerState s1 : register(s1);

// t3 sampled with s1 (point, wrap), and t0 loaded and sampled with s0, which is unbound: D3D11's
// default sampler (linear, clamp).
float4 ps_textures(Varyings i) : SV_Target {
    return float4(t0.Load(int3(1, 0, 0)).x, t3.Sample(s1, float2(1.25, 0.25)).x, t0.SampleLevel(s0, float2(-1.0, 0.5), 0).x, 1);
}

// t7 is unbound: it reads 0.
float4 ps_nulls(Varyings i) : SV_Target { return t7.Load(int3(0, 0, 0)) + float4(0, 0, 0, 2); }

// Unbound views sampled read 0, all four components, comparisons too though s2's always pass.
Texture2D<float> t8 : register(t8);
TextureCube<float> t9 : register(t9);
SamplerComparisonState s2 : register(s2);

float4 ps_null_samples(Varyings i) : SV_Target {
    float2 at = i.position.xy * 0.3;
    float4 plain = t7.Sample(s1, at) + t7.SampleLevel(s1, at, 1) + t7.SampleBias(s1, at, 1);
    return float4(dot(plain, 1), t8.SampleCmpLevelZero(s2, at, 0.5), t8.SampleCmp(s2, at, 0.5) + t9.SampleCmpLevelZero(s2, float3(at, 1), 0.5), plain.w + 2);
}

// 40 views from t20, past what a narrow table holds: their sum, and the last one's value.
Texture2D<float> wide[40] : register(t20);

float4 ps_wide(Varyings i) : SV_Target {
    float sum = 0;
    [unroll] for (uint k = 0; k < 40; ++k) sum += wide[k].Load(int3(0, 0, 0));
    return float4(sum, wide[39].Load(int3(0, 0, 0)), wide[0].Load(int3(0, 0, 0)), 1);
}

// DATA's first two components of the four vs_points writes (Metal links only outputs of the
// input's own width: the pixel stage compiles again for it).
float4 ps_narrow(float4 position : SV_Position, nointerpolation float2 data : DATA) : SV_Target { return float4(data, 0, 1); }
