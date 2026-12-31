// What windows.hlsl writes for both windows.c tests.
#include <stdint.h>
#include <stdio.h>
#define RESULT_WORDS 128
static uint32_t word_at(uint64_t i) { return i < 10 ? (uint32_t)i + 1 : 0; }
static inline int wrong_windows(const uint32_t *result, const uint32_t *edge, const uint32_t *made) {
    static const uint32_t at[8] = {4, 6, 7, 8, 9, 10, 0x3ffffffe, 0x3fffffff};
    static const uint32_t item[8] = {0, 1, 2, 3, 0x33333333, 0x33333334, 0x80000000, 0xffffffff};
    uint32_t expected[RESULT_WORDS + 20];
    for (int k = 0; k < 8; k++) {
        const uint64_t w = at[k], s = 5 * (uint64_t)item[k];
        const uint32_t rows[4][4] = {{word_at(w), word_at(w + 1), word_at(w + 2), word_at(w + 3)}, {word_at(w), word_at(w + 1), word_at(w + 2), word_at(w)},
            {word_at(s), word_at(s + 1), word_at(s + 2), word_at(s + 3)}, {word_at(s + 4), word_at(s + k % 5), word_at(s + 3), word_at(s + 1)}};
        for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) expected[4 * (8 * r + k) + c] = rows[r][c];
    }
    for (int k = 0; k < 20; k++) expected[RESULT_WORDS + k] = 0;
    expected[RESULT_WORDS + 8] = 101; expected[RESULT_WORDS + 9] = 102;
    for (int k = 0; k < 3; k++) expected[RESULT_WORDS + 2 + k] = 105 + (uint32_t)k;
    for (int k = 0; k < 10; k++) expected[RESULT_WORDS + 10 + k] = 201 + (uint32_t)(k % 5) + (uint32_t)(k / 5);
    int wrong = 0;
    for (int k = 0; k < RESULT_WORDS + 20; k++) {
        const uint32_t got = k < RESULT_WORDS ? result[k] : k < RESULT_WORDS + 10 ? edge[k - RESULT_WORDS] : made[k - RESULT_WORDS - 10];
        if (got != expected[k]) { fprintf(stderr, "word %d: %u, expected %u\n", k, got, expected[k]); wrong++; }
    }
    return wrong;
}
