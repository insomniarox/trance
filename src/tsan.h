#pragma once

// ThreadSanitizer only sees the synchronization it can instrument: std::mutex
// and its like, and Qt's own only in a Qt that was itself built for it. The
// few handoffs a stock Qt makes for Trance out of its sight are announced to
// it with these, in a sanitizer build only; anywhere else they are nothing.
// Each use says which guarantee of Qt's it stands for: an announcement that
// claims more than Qt promises would hide a real race.
//
// Built against a Qt made for ThreadSanitizer, define
// TRANCE_NO_TSAN_ANNOTATIONS (CMake's TRANCE_TSAN_ANNOTATIONS=OFF), so that
// Qt's own synchronization is checked instead of taken on trust.

#if defined(__SANITIZE_THREAD__)
#define TRANCE_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define TRANCE_TSAN 1
#endif
#endif

#if defined(TRANCE_TSAN) && !defined(TRANCE_NO_TSAN_ANNOTATIONS)
#include <sanitizer/tsan_interface.h>
namespace tsan {
constexpr bool annotating = true;
// What this thread wrote so far is handed over with the token...
inline void release(void *token) { __tsan_release(token); }
// ...and seen by the thread that takes it after that.
inline void acquire(void *token) { __tsan_acquire(token); }
} // namespace tsan
#else
namespace tsan {
constexpr bool annotating = false;
inline void release(void *) {}
inline void acquire(void *) {}
} // namespace tsan
#endif
