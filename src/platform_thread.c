/** @file platform_thread.c
 *  @brief Win32 / pthread implementation of the threading primitives.
 */

/* Same feature-test rules as platform.c: _POSIX_C_SOURCE for pthread_condattr_setclock and
 * clock_gettime under -std=c11; _DARWIN_C_SOURCE on macOS, where it also exposes
 * pthread_cond_timedwait_relative_np. */
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "platform_thread.h"

#include <stdlib.h>

#if defined(_WIN32)

#include <process.h>

typedef struct {
    platform_thread_fn fn;
    void *arg;
} spotic_thread_start_t;

static unsigned __stdcall spotic_thread_trampoline(void *param)
{
    spotic_thread_start_t start = *(spotic_thread_start_t *)param;

    free(param); /* the creator handed the block over: copy first, then release it */
    start.fn(start.arg);
    return 0U;
}

int platform_thread_create(platform_thread_t *out, platform_thread_fn fn, void *arg)
{
    spotic_thread_start_t *start;
    uintptr_t handle;

    if (out == NULL) {
        return -1;
    }
    out->handle = NULL;
    if (fn == NULL) {
        return -1;
    }
    start = (spotic_thread_start_t *)malloc(sizeof(*start));
    if (start == NULL) {
        return -1;
    }
    start->fn = fn;
    start->arg = arg;
    handle = _beginthreadex(NULL, 0U, spotic_thread_trampoline, start, 0U, NULL);
    if (handle == 0U) {
        free(start);
        return -1;
    }
    out->handle = (HANDLE)handle;
    return 0;
}

int platform_thread_join(platform_thread_t *thread)
{
    int rc;

    if (thread == NULL || thread->handle == NULL) {
        return -1;
    }
    rc = (WaitForSingleObject(thread->handle, INFINITE) == WAIT_OBJECT_0) ? 0 : -1;
    (void)CloseHandle(thread->handle);
    thread->handle = NULL;
    return rc;
}

int platform_mutex_init(platform_mutex_t *mutex)
{
    if (mutex == NULL) {
        return -1;
    }
    InitializeCriticalSection(&mutex->cs);
    return 0;
}

void platform_mutex_destroy(platform_mutex_t *mutex)
{
    if (mutex != NULL) {
        DeleteCriticalSection(&mutex->cs);
    }
}

void platform_mutex_lock(platform_mutex_t *mutex)
{
    EnterCriticalSection(&mutex->cs);
}

void platform_mutex_unlock(platform_mutex_t *mutex)
{
    LeaveCriticalSection(&mutex->cs);
}

int platform_cond_init(platform_cond_t *cond)
{
    if (cond == NULL) {
        return -1;
    }
    InitializeConditionVariable(&cond->cv);
    return 0;
}

void platform_cond_destroy(platform_cond_t *cond)
{
    (void)cond; /* Win32 condition variables hold no resources */
}

void platform_cond_signal(platform_cond_t *cond)
{
    WakeConditionVariable(&cond->cv);
}

void platform_cond_broadcast(platform_cond_t *cond)
{
    WakeAllConditionVariable(&cond->cv);
}

int platform_cond_wait_ms(platform_cond_t *cond, platform_mutex_t *mutex, uint32_t timeout_ms)
{
    if (cond == NULL || mutex == NULL) {
        return -1;
    }
    /* INFINITE is 0xFFFFFFFF: a caller's "very long" timeout must never become "forever". */
    if (timeout_ms == INFINITE) {
        timeout_ms = INFINITE - 1U;
    }
    if (SleepConditionVariableCS(&cond->cv, &mutex->cs, timeout_ms) != 0) {
        return 0;
    }
    return (GetLastError() == ERROR_TIMEOUT) ? 1 : -1;
}

#else /* POSIX */

#include <errno.h>
#include <time.h>

/* Timed waits should not be fooled by a wall-clock jump. Linux/Android select CLOCK_MONOTONIC
 * through the condition attribute; macOS has a relative-time wait; elsewhere the default
 * (realtime) clock is used. */
#if defined(__APPLE__)
#define SPOTIC_COND_RELATIVE_WAIT 1
#elif defined(__linux__) || defined(__ANDROID__)
#define SPOTIC_COND_MONOTONIC 1
#endif

typedef struct {
    platform_thread_fn fn;
    void *arg;
} spotic_thread_start_t;

/* pthread entry points return void *: the adapter avoids casting between function types. */
static void *spotic_thread_entry(void *param)
{
    spotic_thread_start_t start = *(spotic_thread_start_t *)param;

    free(param);
    start.fn(start.arg);
    return NULL;
}

int platform_thread_create(platform_thread_t *out, platform_thread_fn fn, void *arg)
{
    spotic_thread_start_t *start;

    if (out == NULL) {
        return -1;
    }
    out->joinable = false;
    if (fn == NULL) {
        return -1;
    }
    start = (spotic_thread_start_t *)malloc(sizeof(*start));
    if (start == NULL) {
        return -1;
    }
    start->fn = fn;
    start->arg = arg;
    if (pthread_create(&out->handle, NULL, spotic_thread_entry, start) != 0) {
        free(start);
        return -1;
    }
    out->joinable = true;
    return 0;
}

int platform_thread_join(platform_thread_t *thread)
{
    if (thread == NULL || !thread->joinable) {
        return -1;
    }
    thread->joinable = false;
    return (pthread_join(thread->handle, NULL) == 0) ? 0 : -1;
}

int platform_mutex_init(platform_mutex_t *mutex)
{
    return (mutex != NULL && pthread_mutex_init(&mutex->mutex, NULL) == 0) ? 0 : -1;
}

void platform_mutex_destroy(platform_mutex_t *mutex)
{
    if (mutex != NULL) {
        (void)pthread_mutex_destroy(&mutex->mutex);
    }
}

void platform_mutex_lock(platform_mutex_t *mutex)
{
    (void)pthread_mutex_lock(&mutex->mutex);
}

void platform_mutex_unlock(platform_mutex_t *mutex)
{
    (void)pthread_mutex_unlock(&mutex->mutex);
}

int platform_cond_init(platform_cond_t *cond)
{
    pthread_condattr_t attr;
    int rc;

    if (cond == NULL) {
        return -1;
    }
    if (pthread_condattr_init(&attr) != 0) {
        return -1;
    }
    rc = 0;
#if defined(SPOTIC_COND_MONOTONIC)
    rc = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
#endif
    if (rc == 0) {
        rc = pthread_cond_init(&cond->cond, &attr);
    }
    (void)pthread_condattr_destroy(&attr);
    return (rc == 0) ? 0 : -1;
}

void platform_cond_destroy(platform_cond_t *cond)
{
    if (cond != NULL) {
        (void)pthread_cond_destroy(&cond->cond);
    }
}

void platform_cond_signal(platform_cond_t *cond)
{
    (void)pthread_cond_signal(&cond->cond);
}

void platform_cond_broadcast(platform_cond_t *cond)
{
    (void)pthread_cond_broadcast(&cond->cond);
}

int platform_cond_wait_ms(platform_cond_t *cond, platform_mutex_t *mutex, uint32_t timeout_ms)
{
    struct timespec ts;
    int rc;

    if (cond == NULL || mutex == NULL) {
        return -1;
    }
#if defined(SPOTIC_COND_RELATIVE_WAIT)
    ts.tv_sec = (time_t)(timeout_ms / 1000U);
    ts.tv_nsec = (long)(timeout_ms % 1000U) * 1000000L;
    rc = pthread_cond_timedwait_relative_np(&cond->cond, &mutex->mutex, &ts);
#else
    {
#if defined(SPOTIC_COND_MONOTONIC)
        const clockid_t clock = CLOCK_MONOTONIC;
#else
        const clockid_t clock = CLOCK_REALTIME;
#endif
        if (clock_gettime(clock, &ts) != 0) {
            return -1;
        }
        ts.tv_sec += (time_t)(timeout_ms / 1000U);
        ts.tv_nsec += (long)(timeout_ms % 1000U) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
    }
    rc = pthread_cond_timedwait(&cond->cond, &mutex->mutex, &ts);
#endif
    if (rc == 0) {
        return 0;
    }
    return (rc == ETIMEDOUT) ? 1 : -1;
}

#endif /* _WIN32 */
