// Built into ThreadSanitizer builds only (CMakeLists.txt adds it when
// TRANCE_SANITIZE has thread).
//
// A stock Qt on glibc ends its threads in QThread::wait() with
// pthread_clockjoin_np, which GCC's ThreadSanitizer doesn't intercept
// (Qt's own configure turns it off in a ThreadSanitizer build of Qt for
// that reason). The sanitizer then never learns that the thread ended, glibc
// gives its pthread_t to the next thread, and the sanitizer's own thread
// registry fails a check ("live_.try_emplace") when that one starts.
//
// Defined here, in the executable, it is the one Qt's call binds to, and it
// joins with the calls the sanitizer does intercept: pthread_join without a
// deadline, pthread_timedjoin_np with one, moved onto the clock that takes.

#include <pthread.h>
#include <time.h>

extern "C" int pthread_clockjoin_np(pthread_t thread, void **result, clockid_t clock, const struct timespec *deadline) {
    if (!deadline)
        return pthread_join(thread, result);
    if (clock == CLOCK_REALTIME)
        return pthread_timedjoin_np(thread, result, deadline);
    timespec now {}, wallNow {};
    clock_gettime(clock, &now);
    clock_gettime(CLOCK_REALTIME, &wallNow);
    long long left = (deadline->tv_sec - now.tv_sec) * 1000000000LL + (deadline->tv_nsec - now.tv_nsec);
    if (left < 0)
        left = 0;
    const long long at = wallNow.tv_nsec + left;
    const timespec wall {wallNow.tv_sec + time_t(at / 1000000000LL), long(at % 1000000000LL)};
    return pthread_timedjoin_np(thread, result, &wall);
}
