/* What one_sample.hlsl writes for both one_sample.c tests: a 2 x 2 texture of 1 to 4, two layers of 11 to 14 and 21 to 24,
 * and a 4x texture cleared to 7. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define WORDS 28
static const float plain_texels[4] = {1, 2, 3, 4};
static const float layer_texels[2][4] = {{11, 12, 13, 14}, {21, 22, 23, 24}};
static inline int wrong_words(const uint32_t *words) {
    float expected[16];
    memcpy(expected, plain_texels, 16);
    memcpy(expected + 4, layer_texels, 32);
    for (int k = 12; k < 16; k++) expected[k] = 7;
    static const uint32_t facts[12] = {2, 2, 1, 0, 2, 2, 2, 1, 2, 2, 4, 0};
    int wrong = 0;
    for (int k = 0; k < 16; k++) {
        float got;
        memcpy(&got, words + k, 4);
        if (got != expected[k]) { fprintf(stderr, "texel %d: %g, expected %g\n", k, got, expected[k]); wrong++; }
    }
    for (int k = 0; k < 12; k++)
        if (words[16 + k] != facts[k]) { fprintf(stderr, "fact %d: %u, expected %u\n", k, words[16 + k], facts[k]); wrong++; }
    return wrong;
}
