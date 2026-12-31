// A small framebuffer kept on the CPU: two color slots, a depth and a stencil buffer, each of two layers of 8 x 8 pixels, which
// tests/d3d*/mid_clears.c and tests/gl/mid_clears.c draw rectangles into and clear beside the GPU, in the same random order (a seed's),
// and compare with it. What they look for is a clear in the middle of drawing: that it clears what it names, all of it whatever the
// viewport, and nothing else, keeps what was drawn before, and is not counted as drawn.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { SIDE = 8, PIXELS = SIDE * SIDE, LAYERS = 2, SLOTS = 2 };

typedef struct {
    uint32_t color[SLOTS][LAYERS][PIXELS];
    float depth[LAYERS][PIXELS];
    uint8_t stencil[LAYERS][PIXELS];
} Model;

// Pixels x0 <= x < x1, y0 <= y < y1.
typedef struct { int x0, y0, x1, y1; } Area;
static const Area whole_area = {0, 0, SIDE, SIDE};

// How draws test: depth (LESS, written) or not; stencil not (0), replaced by the reference (1), or equal to it (2).
typedef struct { int depth, stencil; unsigned reference; } Tests;

static uint32_t random_state = 0x2545f491u;
static inline unsigned pick(unsigned n) {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return (random_state >> 8) % n;
}

static inline Area pick_area(void) {
    Area a;
    a.x0 = (int)pick(SIDE), a.y0 = (int)pick(SIDE);
    a.x1 = a.x0 + 1 + (int)pick((unsigned)(SIDE - a.x0)), a.y1 = a.y0 + 1 + (int)pick((unsigned)(SIDE - a.y0));
    return a;
}

static inline Area meet(Area a, Area b) {
    Area c = {a.x0 > b.x0 ? a.x0 : b.x0, a.y0 > b.y0 ? a.y0 : b.y0, a.x1 < b.x1 ? a.x1 : b.x1, a.y1 < b.y1 ? a.y1 : b.y1};
    return c;
}

// Quarters, which every depth format holds within a step.
static inline float pick_depth(void) { return (float)pick(5) / 4; }

// RGBA bytes of 0 or 255, red lowest.
static inline uint32_t pick_color(void) {
    uint32_t c = 0;
    for (int k = 0; k < 4; k++) c |= pick(2) ? 0xffu << (8 * k) : 0;
    return c;
}

// Fills `area` at depth z, into `layers` of the color slots (-1: none bound) and `depth_layer` (-1). The samples that passed.
static inline unsigned model_draw(Model *m, const int layers[SLOTS], int depth_layer, Area area, Tests t, float z, const uint32_t colors[SLOTS]) {
    unsigned passed = 0;
    for (int y = area.y0; y < area.y1; y++)
        for (int x = area.x0; x < area.x1; x++) {
            const int p = y * SIDE + x;
            if (depth_layer >= 0) {
                if (t.stencil == 2 && m->stencil[depth_layer][p] != t.reference) continue;
                if (t.depth && !(z < m->depth[depth_layer][p])) continue;
                if (t.depth) m->depth[depth_layer][p] = z;
                if (t.stencil == 1) m->stencil[depth_layer][p] = (uint8_t)t.reference;
            }
            for (int s = 0; s < SLOTS; s++)
                if (layers[s] >= 0) m->color[s][layers[s]][p] = colors[s];
            passed++;
        }
    return passed;
}

static inline void model_clear_color(Model *m, int slot, int layer, Area area, uint32_t color) {
    for (int y = area.y0; y < area.y1; y++)
        for (int x = area.x0; x < area.x1; x++) m->color[slot][layer][y * SIDE + x] = color;
}

// Clears depth (aspects' bit 0), stencil (bit 1) or both.
static inline void model_clear_depth(Model *m, int layer, Area area, unsigned aspects, float z, unsigned stencil) {
    for (int y = area.y0; y < area.y1; y++)
        for (int x = area.x0; x < area.x1; x++) {
            if (aspects & 1) m->depth[layer][y * SIDE + x] = z;
            if (aspects & 2) m->stencil[layer][y * SIDE + x] = (uint8_t)stencil;
        }
}

// Whether `got` rows, `pitch` bytes apart, are the slot's colors; `mask` the bits compared.
static inline int same_colors(const char *what, const Model *m, int slot, int layer, const void *got, size_t pitch, uint32_t mask) {
    for (int p = 0; p < PIXELS; p++) {
        uint32_t word;
        memcpy(&word, (const char *)got + (size_t)(p / SIDE) * pitch + (size_t)(p % SIDE) * 4, 4);
        if ((word ^ m->color[slot][layer][p]) & mask) {
            fprintf(stderr, "%s: slot %d layer %d (%d, %d) is %08x, expected %08x\n", what, slot, layer, p % SIDE, p / SIDE, word, m->color[slot][layer][p]);
            return 0;
        }
    }
    return 1;
}
