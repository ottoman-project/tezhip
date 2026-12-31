// tests/d3d11/output.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/output.sh).

cbuffer Draw : register(b0) { float4 color; float4 second; };

struct Varyings { float4 position : SV_Position; };

// Positions straight from the buffer, their z the depth.
Varyings vs_main(float3 position : POSITION) {
    Varyings o;
    o.position = float4(position, 1);
    return o;
}

float4 ps_color(Varyings i) : SV_Target { return color; }

// The colour, discarding where its alpha is negative (never, as drawn): a pixel stage that can discard.
float4 ps_discard(Varyings i) : SV_Target {
    if (color.a < 0) discard;
    return color;
}

struct Two { float4 a : SV_Target0; float4 b : SV_Target1; };
Two ps_two(Varyings i) {
    Two o;
    o.a = color;
    o.b = second;
    return o;
}
