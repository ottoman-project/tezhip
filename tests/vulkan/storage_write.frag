#version 450
// tests/vulkan/storage.c: each fragment counts itself, records its position and adds one to
// its 8x8 tile counter.
layout(set = 0, binding = 0, std430) buffer Ids { uint count; uint ids[]; };
layout(set = 0, binding = 1, r32ui) uniform uimage2D tiles;
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    atomicAdd(count, 1u);
    ids[at.y * 32 + at.x] = uint(at.x * 100 + at.y);
    imageAtomicAdd(tiles, at % 8, 1u);
}
