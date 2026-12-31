// tests/perf/hitch.c's materials: hitch.py writes MATERIAL (its number) and NONCE (the run's), so that no shader is in Metal's
// cache, and compiles them for D3D11 (vs_5_0, ps_5_0) and D3D9 (vs_3_0, ps_3_0).
struct Varyings { float4 position : POSITION_OUT; float3 normal : TEXCOORD0; float2 uv : TEXCOORD1; };

Varyings vs_main(float3 position : POSITION, float3 normal : NORMAL, float2 uv : TEXCOORD0) {
    Varyings o;
    o.position = float4(position.xy * (1 + MATERIAL * 0.001), 0.5, 1);
    o.normal = normal * NONCE;
    o.uv = uv;
    return o;
}

float4 ps_main(Varyings i) : COLOR_OUT {
    float3 n = normalize(i.normal + float3(0, 0, 0.001)), sum = float3(0.1, 0.1, MATERIAL * 0.01);
    [unroll] for (int k = 0; k < 6; ++k) {
        float3 to = normalize(float3(sin(k + NONCE), cos(k * 1.7), 1 + k * MATERIAL * 0.1));
        float d = saturate(dot(n, to));
        sum += d * float3(0.2, 0.15, 0.1) + pow(d, 8 + MATERIAL) * float3(i.uv, 0.3);
    }
    return float4(sqrt(sum), 1);
}
