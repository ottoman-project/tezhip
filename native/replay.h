#pragma once
#include <cstdint>

// Private C ABI shared by the native adapters and src/recording/replay.yugo.
struct TzExtent { uint32_t width, height; };
struct TzRect { uint64_t x, y, width, height; };
struct TzDraw {
    uint32_t indices, instances, firstIndex;
    int32_t baseVertex;
    uint32_t firstInstance;
};
