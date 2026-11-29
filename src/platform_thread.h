#ifndef SPOTIC_PLATFORM_THREAD_H
#define SPOTIC_PLATFORM_THREAD_H

/**
 * @file platform_thread.h
 * @brief Minimal portable threads, mutexes and condition variables.
 *
 * Win32 (`_beginthreadex`, CRITICAL_SECTION, CONDITION_VARIABLE) and POSIX (pthreads). C11
 * `<threads.h>` is not used: it is missing on macOS and on older MSVC runtimes.
 *
 * Every function that can fail returns 0 on success and -1 on failure. A mutex/condition
 * variable must be initialised before use, never copied while in use, and destroyed only when no
 * thread is waiting on it.
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef struct {
    HANDLE handle; /**< NULL when no thread is joinable. */
} platform_thread_t;
typedef struct {
    CRITICAL_SECTION cs;
} platform_mutex_t;
typedef struct {
    CONDITION_VARIABLE cv;
} platform_cond_t;
#else
#include <pthread.h>
typedef struct {
    pthread_t handle;
    bool joinable;
} platform_thread_t;
typedef struct {
    pthread_mutex_t mutex;
} platform_mutex_t;
typedef struct {
    pthread_cond_t cond;
} platform_cond_t;
#endif

/** Thread entry point. The argument is whatever platform_thread_create() received. */
typedef void (*platform_thread_fn)(void *arg);

/**
 * @brief Starts a thread running `fn(arg)`.
 * @param out Receives the handle; must be joined with platform_thread_join().
 * @return 0 on success, -1 on failure (`out` is then not joinable).
 */
int platform_thread_create(platform_thread_t *out, platform_thread_fn fn, void *arg);

/**
 * @brief Waits for the thread to finish and releases its handle.
 * @return 0 on success, -1 when `thread` is not joinable or the wait failed. A second call on the
 *         same handle returns -1.
 */
int platform_thread_join(platform_thread_t *thread);

/** @brief Initialises a mutex. */
int platform_mutex_init(platform_mutex_t *mutex);

/** @brief Destroys an unlocked mutex. Safe on NULL. */
void platform_mutex_destroy(platform_mutex_t *mutex);

/** @brief Locks the mutex (blocking). Not recursive: relocking from the owner is undefined. */
void platform_mutex_lock(platform_mutex_t *mutex);

/** @brief Unlocks a mutex held by the calling thread. */
void platform_mutex_unlock(platform_mutex_t *mutex);

/** @brief Initialises a condition variable (timed waits use a monotonic clock where one exists). */
int platform_cond_init(platform_cond_t *cond);

/** @brief Destroys a condition variable nobody waits on. Safe on NULL. */
void platform_cond_destroy(platform_cond_t *cond);

/** @brief Wakes one waiter, if any. */
void platform_cond_signal(platform_cond_t *cond);

/** @brief Wakes every waiter. */
void platform_cond_broadcast(platform_cond_t *cond);

/**
 * @brief Atomically unlocks `mutex` and waits for a signal, for at most `timeout_ms`.
 *
 * `mutex` must be held by the caller and is held again on return. Wake-ups can be spurious: always
 * re-check the predicate in a loop.
 *
 * @return 0 woken (signal, broadcast or spurious), 1 timeout expired, -1 error.
 */
int platform_cond_wait_ms(platform_cond_t *cond, platform_mutex_t *mutex, uint32_t timeout_ms);

#endif /* SPOTIC_PLATFORM_THREAD_H */
