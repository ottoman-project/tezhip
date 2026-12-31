// A dispatch reading a root CBV (b0) and a root SRV (t0, structured), and writing a root UAV (u0,
// raw): word i is input[i] * scale + bias.
cbuffer parameters : register(b0)
{
    uint scale;
    uint bias;
};

StructuredBuffer<uint> input : register(t0);
RWByteAddressBuffer output : register(u0);

[numthreads(16, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    output.Store(4 * id.x, input[id.x] * scale + bias);
}
