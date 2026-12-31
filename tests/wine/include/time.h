#pragma once
#include <stdint.h>
typedef int64_t time_t;
time_t _time64(time_t *);
#define time(t) _time64(t)
struct timespec { int64_t tv_sec, tv_nsec; };
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCK_MONOTONIC_RAW 1
#define CLOCK_UPTIME_RAW 1
int QueryPerformanceCounter(int64_t *);
int QueryPerformanceFrequency(int64_t *);
void Sleep(unsigned);
static inline int clock_gettime(int clock, struct timespec *time) {
    int64_t now, rate;
    (void)clock;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&rate);
    time->tv_sec = now / rate;
    time->tv_nsec = (int64_t)((double)(now % rate) * 1e9 / (double)rate);
    return 0;
}
static inline uint64_t clock_gettime_nsec_np(int clock) {
    struct timespec t;
    clock_gettime(clock, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
static inline int nanosleep(const struct timespec *time, struct timespec *left) {
    (void)left;
    Sleep((unsigned)(time->tv_sec * 1000 + (time->tv_nsec + 999999) / 1000000));
    return 0;
}
typedef long clock_t;
#define CLOCKS_PER_SEC 1000
clock_t clock(void);
