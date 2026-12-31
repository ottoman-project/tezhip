#pragma once
#include <stdint.h>
#include <time.h>
/* Mutexes are SRW locks and conditions a counter waited on by address. */
typedef struct { void *lock; } pthread_mutex_t;
typedef struct { uint32_t turn; } pthread_cond_t;
typedef struct tezhip_thread { void *handle, *(*run)(void *), *context, *result; } *pthread_t;
#define PTHREAD_MUTEX_INITIALIZER {0}
#define PTHREAD_COND_INITIALIZER {0}
void AcquireSRWLockExclusive(void *);
void ReleaseSRWLockExclusive(void *);
int WaitOnAddress(void *, void *, size_t, unsigned);
void WakeByAddressSingle(void *);
void WakeByAddressAll(void *);
void *CreateThread(void *, size_t, unsigned (*)(void *), void *, unsigned, unsigned *);
unsigned WaitForSingleObject(void *, unsigned);
int CloseHandle(void *);
unsigned GetCurrentThreadId(void);
void *malloc(size_t);
void free(void *);
static inline int pthread_mutex_init(pthread_mutex_t *m, const void *a) { (void)a; m->lock = 0; return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t *m) { AcquireSRWLockExclusive(&m->lock); return 0; }
static inline int pthread_mutex_unlock(pthread_mutex_t *m) { ReleaseSRWLockExclusive(&m->lock); return 0; }
static inline int pthread_cond_init(pthread_cond_t *c, const void *a) { (void)a; c->turn = 0; return 0; }
static inline int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) {
    uint32_t turn = __atomic_load_n(&c->turn, __ATOMIC_SEQ_CST);
    pthread_mutex_unlock(m);
    WaitOnAddress(&c->turn, &turn, sizeof turn, 0xffffffffu);
    return pthread_mutex_lock(m);
}
/* `until` is by clock_gettime, time.h's. */
static inline int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *until) {
    struct timespec now;
    uint32_t turn = __atomic_load_n(&c->turn, __ATOMIC_SEQ_CST);
    clock_gettime(0, &now);
    int64_t left = (until->tv_sec - now.tv_sec) * 1000 + (until->tv_nsec - now.tv_nsec) / 1000000;
    if (left <= 0) return 138;                                                       /* ETIMEDOUT */
    pthread_mutex_unlock(m);
    WaitOnAddress(&c->turn, &turn, sizeof turn, (unsigned)left);
    pthread_mutex_lock(m);
    return 0;
}
static inline int pthread_cond_signal(pthread_cond_t *c) { __atomic_fetch_add(&c->turn, 1, __ATOMIC_SEQ_CST); WakeByAddressSingle(&c->turn); return 0; }
static inline int pthread_cond_broadcast(pthread_cond_t *c) { __atomic_fetch_add(&c->turn, 1, __ATOMIC_SEQ_CST); WakeByAddressAll(&c->turn); return 0; }
static unsigned tezhip_thread_run(void *raw) { pthread_t t = raw; t->result = t->run(t->context); return 0; }
static inline int pthread_create(pthread_t *out, const void *a, void *(*run)(void *), void *context) {
    (void)a;
    pthread_t t = malloc(sizeof *t);
    if (!t) return 12;
    t->run = run; t->context = context; t->result = 0;
    t->handle = CreateThread(0, 0, tezhip_thread_run, t, 0, 0);
    if (!t->handle) { free(t); return 11; }
    *out = t;
    return 0;
}
static inline int pthread_join(pthread_t t, void **result) {
    WaitForSingleObject(t->handle, 0xffffffffu);
    CloseHandle(t->handle);
    if (result) *result = t->result;
    free(t);
    return 0;
}
