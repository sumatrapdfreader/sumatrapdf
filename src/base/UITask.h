/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include <errno.h>

namespace uitask {

enum class Dispatch {
    Native,
    Queue
};

void Initialize(Dispatch dispatch = Dispatch::Native);
void Destroy();

bool IsMainUIThread();

void DrainQueue();

void SetWakeupFn(void (*fn)());

bool Post(const Func0& fn, Kind kind = nullptr);

} // namespace uitask

constexpr i64 kUIBlockingOpMs = 1000;
void logUIBlockingOp(Str msg, i64 duration, bool* alreadyLogged);

template <typename MakeMessage>
void LogTimedUIBlockingOp(u64 start, bool* alreadyLogged, MakeMessage makeMessage) {
    i64 duration = (i64)(GetTickCount64() - start);
    if (duration <= kUIBlockingOpMs || *alreadyLogged) {
        return;
    }
#if OS_WIN
    DWORD lastError = GetLastError();
    defer {
        SetLastError(lastError);
    };
#endif
    int error = errno;
    defer {
        errno = error;
    };
    logUIBlockingOp(makeMessage(), duration, alreadyLogged);
}

// Measure only on the UI thread and format the message only when reporting a stall.
#define LOG_UI_BLOCKING_OP(...)                                                                             \
    static bool didLogUIBlockingOp = false;                                                                 \
    const u64 uiBlockingOpStart = uitask::IsMainUIThread() && !didLogUIBlockingOp ? GetTickCount64() : 0;   \
    defer {                                                                                                 \
        if (uiBlockingOpStart != 0) {                                                                       \
            LogTimedUIBlockingOp(uiBlockingOpStart, &didLogUIBlockingOp, [&] { return fmt(__VA_ARGS__); }); \
        }                                                                                                   \
    }
