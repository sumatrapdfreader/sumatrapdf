/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// A watchdog pings the UI thread and captures its stack if the ping times out.
// Debug builds with symbols also capture worker stacks. Resolve addresses and
// write the report after resuming the threads, when their locks are available.

#include "base/Base.h"

#include "HangDetector.h"

#if OS_WIN

#include "base/WinDynCalls.h"
#include "base/DbgHelpDyn.h"
#include "base/File.h"
#include "base/Timer.h"
#include "base/Win.h"

#include "SumatraConfig.h"
#include "SumatraLog.h"

// Match the five-second hung-window timeout documented for Windows.
constexpr int kHangThresholdMs = 5000;
// pause between pings; the ping itself blocks for up to kHangThresholdMs
constexpr int kPingIntervalMs = 1000;
// callstacks are noisy and a hang tends to repeat, so cap them per session
constexpr int kMaxHangReports = 10;
constexpr int kMaxThreads = 128;
constexpr int kMaxFrames = 64;

struct ThreadStack {
    ThreadId tid;
    int nAddrs;
    u64 addrs[kMaxFrames];
};

enum class HangReport {
    UiStack,
    ProcessStacks
};

static HWND gHwndPing = nullptr;
static HANDLE gStopEvent = nullptr;
static ThreadHandle gWatchdogThread = nullptr;
static ThreadId gUiThreadId = 0;
static ThreadId gWatchdogThreadId = 0;
static int gHangReportsLeft = kMaxHangReports;
static Str gHangLogPath;
// buffers are allocated up front: nothing may allocate while threads are frozen
static ThreadStack* gStacks = nullptr;
static ThreadHandle* gThreadHandles = nullptr;

bool IsUiHangDetectorRunning() {
    return gWatchdogThread != nullptr;
}

// Symbols: the .pdb next to the .exe, which only a local build has.
static bool EnsureSymbols() {
    TempWStr ws = ToWStrTemp(GetSelfExeDirTemp());
    if (!dbghelp::Initialize(ws, false)) {
        return false;
    }
    if (dbghelp::HasSymbols()) {
        return true;
    }
    // dbghelp was already initialized with a path that doesn't find our .pdb
    // (e.g. by the crash handler), so re-initialize with ours
    if (!dbghelp::Initialize(ws, true)) {
        return false;
    }
    return dbghelp::HasSymbols();
}

// Only log threads that are ours: the UI thread, or one started by
// StartThread() / RunAsync() (they all run under ThreadFunc0). Threads from the
// system or a third-party dll tell us nothing about our hang.
static bool IsOurThread(ThreadId tid, Str callstack) {
    if (tid == gUiThreadId) {
        // the UI thread's stack can be deeper than kMaxFrames while blocked, so
        // don't rely on WinMain still being in the captured part
        return true;
    }
    static Str validThreads[] = {
        StrL("WinMain"),
        StrL("ThreadFunc0"),
        StrL("RenderCacheThread"),
    };
    for (auto& s : validThreads) {
        if (str::Contains(callstack, s)) return true;
    }
    return false;
}

// StackWalk64 can block on a dbghelp, loader or function-table lock a frozen
// thread holds, so it runs on a walker thread the watchdog stops waiting for
constexpr int kWalkTimeoutMs = 2000;
static HANDLE gWalkGo = nullptr;
static ThreadHandle gWalker = nullptr;
static int gWalkCount = 0;

static DWORD WINAPI WalkFrozenStacks(LPVOID) {
    WaitForSingleObject(gWalkGo, INFINITE);
    for (int i = 0; i < gWalkCount; i++) {
        gStacks[i].nAddrs = dbghelp::GetSuspendedThreadCallstackAddrs(gThreadHandles[i], gStacks[i].addrs, kMaxFrames);
    }
    return 0;
}

// Capture the UI thread, plus workers for a debug report. Allocates nothing
// between the first suspend and the last resume.
static int CollectFrozenStacks(ThreadId walkerId, HangReport report) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return 0;
    }

    DWORD pid = GetCurrentProcessId();
    DWORD access = THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION | THREAD_SUSPEND_RESUME;
    int n = 0;
    THREADENTRY32 te32;
    te32.dwSize = sizeof(te32);
    BOOL ok = Thread32First(snap, &te32);
    while (ok && n < kMaxThreads) {
        bool skip =
            te32.th32OwnerProcessID != pid || te32.th32ThreadID == gWatchdogThreadId || te32.th32ThreadID == walkerId;
        skip |= report == HangReport::UiStack && te32.th32ThreadID != gUiThreadId;
        if (!skip) {
            ThreadHandle h = OpenThread(access, false, te32.th32ThreadID);
            if (h) {
                gThreadHandles[n] = h;
                gStacks[n].tid = te32.th32ThreadID;
                gStacks[n].nAddrs = 0;
                n++;
            }
        }
        ok = Thread32Next(snap, &te32);
    }
    CloseHandle(snap);
    gWalkCount = n;

    for (int i = 0; i < n; i++) {
        SuspendThread(gThreadHandles[i]);
    }
    SetEvent(gWalkGo);
    DWORD res = WaitForSingleObject(gWalker, kWalkTimeoutMs);
    for (int i = 0; i < n; i++) {
        ResumeThread(gThreadHandles[i]);
    }
    if (res != WAIT_OBJECT_0) {
        // the lock holder runs again, so the walker finishes; its stacks are of running threads
        WaitForSingleObject(gWalker, INFINITE);
        log(StrL("CollectFrozenStacks: stack walk blocked on a frozen thread, no report\n"));
        n = 0;
    }

    for (int i = 0; i < gWalkCount; i++) {
        SafeCloseThreadHandle(&gThreadHandles[i]);
    }
    return n;
}

// Runs CollectFrozenStacks() with a walker thread that waits for the threads
// to be frozen. Returns how many threads were captured.
static int CollectStacks(HangReport report) {
    gWalkGo = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!gWalkGo) {
        return 0;
    }
    gWalkCount = 0;
    ThreadId walkerId = 0;
    gWalker = CreateThread(nullptr, 0, WalkFrozenStacks, nullptr, 0, &walkerId);
    int n = 0;
    if (gWalker) {
        n = CollectFrozenStacks(walkerId, report);
        // releases the walker if CollectFrozenStacks() returned before freezing
        SetEvent(gWalkGo);
        WaitForSingleObject(gWalker, INFINITE);
        SafeCloseThreadHandle(&gWalker);
    }
    SafeCloseHandle(&gWalkGo);
    return n;
}

static void AppendUiStack(str::Builder& s, int nThreads) {
    for (int i = 0; i < nThreads; i++) {
        ThreadStack& ts = gStacks[i];
        if (ts.tid != gUiThreadId || ts.nAddrs == 0) {
            continue;
        }
        s.Append(fmt("Thread %x (UI thread, module+RVA)\n", (uint)ts.tid));
        for (int j = 0; j < ts.nAddrs; j++) {
            dbghelp::AppendRawFrame(s, ts.addrs[j]);
        }
        return;
    }
    s.Append(StrL("UI thread stack unavailable\n"));
}

static void AppendSymbolizedStacks(str::Builder& s, int nThreads) {
    for (int i = 0; i < nThreads; i++) {
        ThreadStack& ts = gStacks[i];
        if (ts.nAddrs == 0) {
            continue;
        }
        str::Builder cs;
        cs.Reserve(2048);
        for (int j = 0; j < ts.nAddrs; j++) {
            dbghelp::GetAddressInfo(cs, (DWORD64)ts.addrs[j], false);
        }
        Str csStr = ToStr(cs);
        if (!IsOurThread(ts.tid, csStr)) {
            continue;
        }
        Str what = (ts.tid == gUiThreadId) ? StrL(" (UI thread)") : StrL("");
        s.Append(fmt("\nThread %x%s\n", (int)ts.tid, what));
        s.Append(csStr);
    }
}

static void ReportHang(double blockedMs) {
    if (gHangReportsLeft <= 0) {
        return;
    }
    bool symbolize = gIsDebugBuild && EnsureSymbols();
    bool canWalk = symbolize || dbghelp::Initialize({}, false);
    if (symbolize) {
        // Warm up module and symbol lookup before suspending any workers.
        dbghelp::GetCurrentThreadCallstackTemp();
    }
    HangReport report = symbolize ? HangReport::ProcessStacks : HangReport::UiStack;
    int nThreads = canWalk ? CollectStacks(report) : 0;

    gHangReportsLeft--;
    str::Builder s;
    s.Append(fmt("UI thread blocked for at least %d ms (report %d of %d)\n", (int)blockedMs,
                 kMaxHangReports - gHangReportsLeft, kMaxHangReports));
    s.Append(fmt("Build: %s (%s)\n", currentVersion, gitCommitId));
    AppendUiStack(s, nThreads);
    if (symbolize) {
        AppendSymbolizedStacks(s, nThreads);
    }
    log(ToStr(s));
    if (gHangLogPath) {
        WriteCurrentLogToFile(gHangLogPath);
    }
}

static void HangDetectorThreadFunc() {
    gWatchdogThreadId = GetCurrentThreadId();
    bool inHang = false;
    for (;;) {
        DWORD res = WaitForSingleObject(gStopEvent, kPingIntervalMs);
        if (res != WAIT_TIMEOUT) {
            return; // stopped (or the event went away)
        }
        // WM_NULL is handled by DefWindowProc: this only measures how long
        // until the UI thread gets around to pumping messages
        auto t = TimeGet();
        DWORD_PTR unused = 0;
        SetLastError(ERROR_SUCCESS);
        LRESULT ok = SendMessageTimeoutW(gHwndPing, WM_NULL, 0, 0, SMTO_NORMAL, kHangThresholdMs, &unused);
        DWORD err = GetLastError();
        double ms = TimeSinceInMs(t);
        if (ok != 0) {
            if (inHang) {
                logf("UI thread is responsive again (ping took %.0f ms)\n", ms);
                inHang = false;
            }
            continue;
        }
        if (WaitForSingleObject(gStopEvent, 0) != WAIT_TIMEOUT) {
            return; // StopUiHangDetector signaled while SendMessageTimeoutW was blocked
        }
        if (err != ERROR_TIMEOUT) {
            continue; // window is gone, we're shutting down
        }
        if (inHang) {
            continue; // same hang, already reported
        }
        inHang = true;
        ReportHang(ms);
    }
}

// Call from the UI thread. If the app is already logging to a file, log() writes there.
void StartUiHangDetector(Str logPath) {
    if (IsUiHangDetectorRunning()) {
        return;
    }
    // message-only window owned by the UI thread: a ping to it is answered by
    // the UI thread's message loop, which is exactly what we want to time
    gHwndPing = CreateWindowExW(0, WC_STATICW, L"SumatraPDF hang detector", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    if (!gHwndPing) {
        log(StrL("StartUiHangDetector: failed to create the ping window\n"));
        return;
    }
    gStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    gStacks = AllocArray<ThreadStack>(nullptr, kMaxThreads);
    gThreadHandles = AllocArray<ThreadHandle>(nullptr, kMaxThreads);
    if (!gStopEvent || !gStacks || !gThreadHandles) {
        StopUiHangDetector();
        return;
    }
    gUiThreadId = GetCurrentThreadId();
    gHangReportsLeft = kMaxHangReports;
    if (len(gLogFilePath) == 0 && logPath) {
        gHangLogPath = str::Dup(logPath);
    }
    auto fn = MkFunc0Void(HangDetectorThreadFunc);
    gWatchdogThread = StartThread(fn, StrL("HangDetector"));
    if (!gWatchdogThread) {
        StopUiHangDetector();
        return;
    }
    logf("StartUiHangDetector: threshold %d ms, up to %d reports\n", kHangThresholdMs, kMaxHangReports);
}

// Wait for h while still taking messages other threads send to this one. The
// watchdog's ping is a SendMessageTimeoutW to a window of the UI thread: if one
// is in flight when the UI thread stops the detector, a plain wait leaves both
// waiting on each other until the ping times out, 5 s added to every exit after
// a busy moment (#6651).
static DWORD WaitTakingSentMessages(HANDLE h, DWORD timeoutMs) {
    u64 end = GetTickCount64() + timeoutMs;
    for (;;) {
        u64 now = GetTickCount64();
        DWORD left = now >= end ? 0 : (DWORD)(end - now);
        DWORD res = MsgWaitForMultipleObjects(1, &h, FALSE, left, QS_SENDMESSAGE);
        if (res != WAIT_OBJECT_0 + 1) {
            return res;
        }
        // a peek delivers the sent message; posted ones stay queued
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
}

void StopUiHangDetector() {
    if (gStopEvent) {
        SetEvent(gStopEvent);
    }
    if (gWatchdogThread) {
        // the ping blocks for up to kHangThresholdMs, so give it that long
        DWORD res = WaitTakingSentMessages(gWatchdogThread, kHangThresholdMs + 1000);
        if (res == WAIT_TIMEOUT) {
            // still in ReportHang (symbolizing can take seconds): it reads
            // gStacks and the event, so leak them rather than free under it
            log(StrL("StopUiHangDetector: watchdog still busy, not freeing its state\n"));
            return;
        }
        SafeCloseThreadHandle(&gWatchdogThread);
    }
    SafeCloseHandle(&gStopEvent);
    if (gHwndPing) {
        DestroyWindow(gHwndPing);
        gHwndPing = nullptr;
    }
    Free(nullptr, gStacks);
    gStacks = nullptr;
    Free(nullptr, (void*)gThreadHandles);
    gThreadHandles = nullptr;
    str::FreePtr(&gHangLogPath);
}

#elif !OS_WASM

#include "base/UITask.h"

constexpr int kHangThresholdMs = 3000;
constexpr int kPingIntervalMs = 1000;
constexpr int kMaxHangReports = 10;

static ThreadHandle gWatchdogThread = nullptr;
static AtomicBool gShouldStop = 0;
static Mutex gStopMutex;
static ConditionVariable gStopCond;
static AtomicBool gPingPending = 0;
static AtomicInt gHeartbeat = 0;
static int gHangReportsLeft = kMaxHangReports;

bool IsUiHangDetectorRunning() {
    return gWatchdogThread != nullptr;
}

static void HangDetectorPingUi() {
    AtomicIntInc(&gHeartbeat);
    AtomicBoolSet(&gPingPending, false);
}

static void ReportHang() {
    if (gHangReportsLeft <= 0) {
        return;
    }
    gHangReportsLeft--;
    logf("UI thread blocked for at least %d ms (report %d of %d)\n", kHangThresholdMs,
         kMaxHangReports - gHangReportsLeft, kMaxHangReports);
}

static bool WaitForWatchdogStop() {
    timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += kPingIntervalMs / 1000;
    deadline.tv_nsec += (kPingIntervalMs % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    AutoUnlockMutex lock(&gStopMutex);
    int err = 0;
    while (!AtomicBoolGet(&gShouldStop) && err == 0) {
        gStopMutex.NoteUnlocked();
        err = pthread_cond_timedwait(&gStopCond.cond, &gStopMutex.lock, &deadline);
        gStopMutex.NoteLocked();
    }
    return AtomicBoolGet(&gShouldStop);
}

static void HangDetectorThreadFunc() {
    int lastHeartbeat = AtomicIntGet(&gHeartbeat);
    int blockedMs = 0;
    bool inHang = false;
    while (!AtomicBoolGet(&gShouldStop)) {
        if (!AtomicBoolGet(&gPingPending)) {
            AtomicBoolSet(&gPingPending, true);
            uitask::Post(MkFunc0Void(HangDetectorPingUi), "HangDetectorPing");
        }
        if (WaitForWatchdogStop()) {
            return;
        }
        int heartbeat = AtomicIntGet(&gHeartbeat);
        if (heartbeat != lastHeartbeat) {
            if (inHang) {
                log(StrL("UI thread is responsive again\n"));
            }
            lastHeartbeat = heartbeat;
            blockedMs = 0;
            inHang = false;
            continue;
        }
        blockedMs += kPingIntervalMs;
        if (!inHang && blockedMs >= kHangThresholdMs) {
            inHang = true;
            ReportHang();
        }
    }
}

void StartUiHangDetector(Str) {
    if (IsUiHangDetectorRunning()) {
        return;
    }
    gHangReportsLeft = kMaxHangReports;
    AtomicBoolSet(&gShouldStop, false);
    AtomicBoolSet(&gPingPending, false);
    AtomicIntSet(&gHeartbeat, 0);
    gWatchdogThread = StartThread(MkFunc0Void(HangDetectorThreadFunc), StrL("HangDetector"));
    if (!gWatchdogThread) {
        return;
    }
    logf("StartUiHangDetector: threshold %d ms, up to %d reports\n", kHangThresholdMs, kMaxHangReports);
}

void StopUiHangDetector() {
    {
        AutoUnlockMutex lock(&gStopMutex);
        AtomicBoolSet(&gShouldStop, true);
    }
    gStopCond.Wake();
    if (gWatchdogThread) {
        JoinThread(&gWatchdogThread, -1);
    }
}

#else

// wasm has no background thread to run a watchdog.
bool IsUiHangDetectorRunning() {
    return false;
}

void StartUiHangDetector(Str) {}

void StopUiHangDetector() {}

#endif
