// Stores a word (embedded.c). embedded_cs.py adds its root signature, a table of u0, as HLSL's
// RootSignature attribute would.
RWByteAddressBuffer stored : register(u0);

[numthreads(1, 1, 1)]
void main()
{
    stored.Store(0, 0x1234);
}
