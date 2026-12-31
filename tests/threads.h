#include <pthread.h>
#include <stdlib.h>

/* Start together so independent ABI calls retain and release the same owners. */
struct ThreadCheck {
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    int started;
    int (*check)(void *);
    void *context;
};

static void *threadCheck(void *context) {
    struct ThreadCheck *work = context;
    if (pthread_mutex_lock(&work->mutex))
        abort();
    while (!work->started)
        if (pthread_cond_wait(&work->changed, &work->mutex))
            abort();
    if (pthread_mutex_unlock(&work->mutex))
        abort();
    return work->check(work->context) ? work : NULL;
}

static int checkThreads(int (*check)(void *), void *context) {
    struct ThreadCheck work = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, check, context};
    pthread_t threads[4];
    for (unsigned i = 0; i < 4; ++i)
        if (pthread_create(&threads[i], NULL, threadCheck, &work))
            abort();
    if (pthread_mutex_lock(&work.mutex))
        abort();
    work.started = 1;
    if (pthread_cond_broadcast(&work.changed) || pthread_mutex_unlock(&work.mutex))
        abort();
    int failed = 0;
    for (unsigned i = 0; i < 4; ++i) {
        void *result = NULL;
        if (pthread_join(threads[i], &result))
            abort();
        failed |= result != NULL;
    }
    if (pthread_cond_destroy(&work.changed) || pthread_mutex_destroy(&work.mutex))
        abort();
    return failed;
}
