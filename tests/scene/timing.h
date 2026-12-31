#ifndef TEZHIP_TIMING_H
#define TEZHIP_TIMING_H
#include <inttypes.h>
#include <stdio.h>
#include <time.h>
static uint64_t sample_ticks(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
static void frame_sample(const char *route, unsigned draws, unsigned frame, uint64_t begin, uint64_t recorded,
                         uint64_t submitted) {
    if (frame > 0 && frame < 11)
        printf("%s,%u,%" PRIu64 ",%" PRIu64 "\n", route, draws, recorded - begin, submitted - recorded);
}
#endif
