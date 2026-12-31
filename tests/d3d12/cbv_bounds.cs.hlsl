// Dynamic constant-buffer row indexing through root CBVs (b0, b1) and a descriptor-table CBV (b2).
// Exercises valid rows, declared-size boundaries, 32-bit byte-offset wrap (0x10000000), high-bit
// indices (0x80000000, 0xffffffff), and inactive-lane bitcast-float indices (0x0f800000).
cbuffer BigCbv : register(b0)
{
    uint4 big_rows[4096];
};

cbuffer SmallCbv : register(b1)
{
    uint4 small_rows[16];
};

cbuffer TableCbv : register(b2)
{
    uint4 table_rows[16];
};

ByteAddressBuffer indices : register(t0);
RWByteAddressBuffer output : register(u0);

[numthreads(16, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint base = id.x * 16;
    uint r0 = indices.Load(base + 0);
    uint r1 = indices.Load(base + 4);
    uint r2 = indices.Load(base + 8);
    uint active = indices.Load(base + 12);

    uint big_val = big_rows[r0].z;
    uint small_val = small_rows[r1].x;
    uint table_val = table_rows[r2].x;

    // Inactive lanes carry float bit-patterns (1.0f = 0x3f800000 -> ((x << 4) + 8) >> 4 = 0x0f800000).
    uint raw_idx = active != 0 ? r0 : asuint(1.0f);
    uint row = ((raw_idx << 4) + 8) >> 4;
    uint4 row_val = big_rows[row];
    uint inactive_val = active != 0 ? row_val.z : 0x12345678u;

    output.Store4(base, uint4(big_val, small_val, table_val, inactive_val));
}
