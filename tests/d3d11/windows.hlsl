// windows.c's (tests/d3d11 and tests/d3d12): reads and writes of raw and structured buffers inside,
// across and past their ends. words holds 10 words, items two structures of five; each word i holds i + 1.
struct Item { uint a; uint3 b; uint c; };
struct Run { uint v[5]; };
ByteAddressBuffer words : register(t0);
StructuredBuffer<Item> items : register(t1);
StructuredBuffer<Run> runs : register(t2);
RWByteAddressBuffer result : register(u0);
RWByteAddressBuffer edge : register(u1);      // 10 words
RWStructuredBuffer<Item> made : register(u2); // two structures

[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    // Rows of four words: raw windows from words 4, 6, 7, 8, 9, 10, 0x3ffffffe and 0x3fffffff.
    static const uint at[8] = {4, 6, 7, 8, 9, 10, 0x3ffffffe, 0x3fffffff};
    uint k = id.x;
    result.Store4(16 * k, words.Load4(4 * at[k]));
    result.Store4(16 * (8 + k), uint4(words.Load3(4 * at[k]), words.Load(4 * at[k])));
    // Structures 0, 1, 2 and far ones, and members at a dynamic index.
    static const uint item[8] = {0, 1, 2, 3, 0x33333333, 0x33333334, 0x80000000, 0xffffffff};
    Item i = items[item[k]];
    result.Store4(16 * (16 + k), uint4(i.a, i.b));
    result.Store4(16 * (24 + k), uint4(i.c, runs[item[k]].v[k % 5], items[item[k]].b.zx));
    // Writes across the ends: each thread its own words.
    if (k == 0) edge.Store4(4 * 8, uint4(101, 102, 103, 104));
    if (k == 1) edge.Store3(4 * 2, uint3(105, 106, 107));
    if (k == 2) edge.Store4(4 * 0x3fffffff, uint4(108, 109, 110, 111));
    if (k == 3) edge.Store2(4 * 10, uint2(112, 113));
    Item m = {201 + k, uint3(202, 203, 204) + k, 205 + k};
    made[item[k]] = m;
}
