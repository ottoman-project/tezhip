// tests/d3d11/bounds.c's shaders, compiled with vkd3d-compiler 2.1 (tests/d3d11/bounds.sh).

cbuffer Values : register(b0) { float4 values[4]; };
Buffer<float4> typed : register(t0);
StructuredBuffer<float> items : register(t1);
Texture2D<float4> image : register(t2);

// Pixel (vid, 0) for vertex vid, coloured by its attribute.
struct Varyings { float4 position : SV_Position; nointerpolation float4 colour : COLOR; };
Varyings vs_points(float4 colour : COLOR, uint vid : SV_VertexID) {
    Varyings o;
    o.position = float4((vid + 0.5) / 2.0 - 1.0, 0.5, 0, 1);
    o.colour = colour;
    return o;
}

float4 ps_colour(Varyings i) : SV_Target { return i.colour; }

// Each component adds a read past its resource (0) to a read inside it.
float4 ps_reads(Varyings i) : SV_Target {
    return float4(typed[5].x + typed[1].x, items[10] + items[1], image.Load(int3(5, 5, 0)).x + image.Load(int3(0, 0, 0)).x,
        values[3].x + values[0].x);
}

RWBuffer<float> stored : register(u0);
[numthreads(1, 1, 1)]
void cs_store() {
    stored[1] = 7;
    stored[5] = 9;
}
