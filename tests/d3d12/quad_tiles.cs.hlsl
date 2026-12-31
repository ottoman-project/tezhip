// dxc -T cs_6_6 -E main, with -D FLAT for 64x1 or -D SLICES for 6x8x2.
RWByteAddressBuffer output_buf : register(u0);
groupshared uint counter;

#ifdef FLAT
#define WIDTH 64
#define HEIGHT 1
#define DEPTH 1
#elif defined(SLICES)
#define WIDTH 6
#define HEIGHT 8
#define DEPTH 2
#else
#define WIDTH 8
#define HEIGHT 8
#define DEPTH 1
#endif

[numthreads(WIDTH, HEIGHT, DEPTH)]
void main(uint index : SV_GroupIndex, uint3 local : SV_GroupThreadID,
          uint3 group : SV_GroupID, uint3 global : SV_DispatchThreadID) {
    // Allocate one contiguous range per wave, independent of which wave starts first.
    if (index == 0) counter = 0;
    GroupMemoryBarrierWithGroupSync();
    uint lane = WaveGetLaneIndex();
    uint base;
    InterlockedAdd(counter, lane == 0 ? WaveGetLaneCount() : 0, base);
    uint slot = WaveReadLaneFirst(base) + lane;
    uint tile = group.x + 3 * (group.y + 4 * group.z);
    uint at = (index + WIDTH * HEIGHT * DEPTH * tile) * 32;
    output_buf.Store4(at, uint4(slot, QuadReadAcrossX(index), QuadReadAcrossY(index), QuadReadAcrossDiagonal(index)));
    uint ids = local.x | (local.y << 8) | (local.z << 16) | (lane << 24);
    uint dispatch = global.x | (global.y << 8) | (global.z << 16);
    uint gradients = uint(ddx_fine(float(index))) | (uint(ddy_coarse(float(index))) << 1);
    output_buf.Store4(at + 16, uint4(QuadReadLaneAt(index, 3), QuadReadLaneAt(index, (index + 1) & 3),
                                    ids, dispatch | (gradients << 24)));
}
