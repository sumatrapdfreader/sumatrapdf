/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

// ng: what CrashHandler_posix.cpp needs from Mach: the stack of every thread
// and the images those stacks run through. Frames are written as
// "module + offset" and each module with its Mach-O UUID, which is all
// daily/cmd/sumatra-mac-crashes.ts (hack repo) needs to symbolicate them with atos and the build's .dSYM.

#include "base/Base.h"

#include "base/CrashHandler.h"

#include "base/MacTypesHide.h"
#include <CoreFoundation/CoreFoundation.h>
#include "base/MacTypesShow.h"

#include <dlfcn.h>
#include <execinfo.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <mach-o/loader.h>
// base/Base.h has its own BOOL (int); objc.h's is bool
#define BOOL ObjcBOOL
#include <objc/message.h>
#include <objc/objc-exception.h>
#include <objc/runtime.h>
#undef BOOL
#include <time.h>
#include <pthread.h>
#include <signal.h>
#include <sys/sysctl.h>
#include <sys/ucontext.h>

#if defined(__arm64__)
using ThreadState = arm_thread_state64_t;
constexpr thread_state_flavor_t kThreadFlavor = ARM_THREAD_STATE64;
constexpr mach_msg_type_number_t kThreadStateCount = ARM_THREAD_STATE64_COUNT;
#define kArchName "arm64"
#else
using ThreadState = x86_thread_state64_t;
constexpr thread_state_flavor_t kThreadFlavor = x86_THREAD_STATE64;
constexpr mach_msg_type_number_t kThreadStateCount = x86_THREAD_STATE64_COUNT;
#define kArchName "x86_64"
#endif

constexpr int kMaxFrames = 96;
constexpr int kMaxModules = 64;
constexpr int kMaxThreadName = 64;
constexpr int kUuidLen = 16;

struct Regs {
    uintptr_t pc;
    uintptr_t sp;
    uintptr_t fp;
    uintptr_t lr; // 0 on x86_64
};

struct Module {
    const mach_header_64* hdr;
    const char* path;
};

static Module gModules[kMaxModules];
static int gModuleCount = 0;

static Regs RegsFromState(const ThreadState& s) {
    Regs r{};
#if defined(__arm64__)
    r.pc = (uintptr_t)arm_thread_state64_get_pc(s);
    r.sp = (uintptr_t)arm_thread_state64_get_sp(s);
    r.fp = (uintptr_t)arm_thread_state64_get_fp(s);
    r.lr = (uintptr_t)arm_thread_state64_get_lr(s);
#else
    r.pc = (uintptr_t)s.__rip;
    r.sp = (uintptr_t)s.__rsp;
    r.fp = (uintptr_t)s.__rbp;
#endif
    return r;
}

// a wild frame pointer must end the walk, not fault inside the handler
static bool ReadMem(uintptr_t addr, void* dst, size_t n) {
    vm_size_t got = 0;
    kern_return_t kr = vm_read_overwrite(mach_task_self(), (vm_address_t)addr, n, (vm_address_t)dst, &got);
    return kr == KERN_SUCCESS && got == n;
}

// start of the function addr is in, 0 if unknown
static uintptr_t FunctionStart(uintptr_t addr) {
    Dl_info info{};
    if (addr == 0 || dladdr((void*)addr, &info) == 0) {
        return 0;
    }
    return (uintptr_t)info.dli_saddr;
}

// On arm64 a function that calls nothing (or one that crashed in its prologue)
// has no frame record of its own: fp is still its caller's, so walking fp
// skips the caller, which is only in lr. lr of any other function points into
// that function itself (the return address of the last call it made), so take
// lr only when it is in another function than pc and isn't the frame the walk
// finds next anyway. Like Breakpad's stackwalker, which tries lr for frame 1.
static bool IsLeafCaller(const Regs& r) {
    if (r.lr == 0 || r.pc == 0) {
        return false;
    }
    uintptr_t rec[2];
    if (r.fp && ReadMem(r.fp, rec, sizeof(rec)) && rec[1] == r.lr) {
        return false;
    }
    uintptr_t lrFunc = FunctionStart(r.lr);
    return lrFunc != 0 && lrFunc != FunctionStart(r.pc);
}

// frame records are {caller's fp, return address}, linked through fp.
// tryLr: the crashed thread, where pc may be in a leaf function
static int WalkStack(const Regs& r, uintptr_t* frames, int maxFrames, bool tryLr = false) {
    int n = 0;
    frames[n++] = r.pc;
    if (tryLr && IsLeafCaller(r)) {
        frames[n++] = r.lr;
    }
    if (r.pc == 0) {
        // call through a null pointer: no frame was set up, the caller is
        // in lr (arm64) or on top of the stack (x86_64)
        uintptr_t caller = r.lr;
        if (!caller) {
            ReadMem(r.sp, &caller, sizeof(caller));
        }
        if (caller) {
            frames[n++] = caller;
        }
    }
    uintptr_t fp = r.fp;
    while (fp && n < maxFrames) {
        uintptr_t rec[2];
        if (!ReadMem(fp, rec, sizeof(rec)) || rec[1] == 0) {
            break;
        }
        frames[n++] = rec[1];
        if (rec[0] <= fp) {
            break;
        }
        fp = rec[0];
    }
    return n;
}

static void AppendDec(str::Builder& b, i64 v) {
    char buf[24];
    u64 u;
    if (v < 0) {
        b.AppendChar('-');
        u = (u64)(-(v + 1)) + 1;
    } else {
        u = (u64)v;
    }
    int n = 0;
    do {
        buf[n++] = (char)('0' + (u % 10));
        u /= 10;
    } while (u != 0);
    while (n > 0) {
        b.AppendChar(buf[--n]);
    }
}

static void AppendHex(str::Builder& b, u64 v, int minDigits = 1) {
    char buf[20];
    int n = 0;
    do {
        buf[n++] = "0123456789abcdef"[v & 0xf];
        v >>= 4;
    } while (v != 0 || n < minDigits);
    b.Append(StrL("0x"));
    while (n > 0) {
        b.AppendChar(buf[--n]);
    }
}

static Str BaseName(const char* path) {
    if (!path) {
        return StrL("???");
    }
    const char* slash = strrchr(path, '/');
    return Str(slash ? slash + 1 : path);
}

static void RememberModule(const Dl_info& info) {
    auto hdr = (const mach_header_64*)info.dli_fbase;
    for (int i = 0; i < gModuleCount; i++) {
        if (gModules[i].hdr == hdr) {
            return;
        }
    }
    if (gModuleCount < kMaxModules) {
        gModules[gModuleCount++] = {hdr, info.dli_fname};
    }
}

// "3 0x0000000104a1b2c4 SumatraPDF + 0x1b2c4 (CrashMe() + 12)"
static void AppendFrame(str::Builder& b, int idx, uintptr_t addr) {
    AppendDec(b, idx);
    b.AppendChar(' ');
    AppendHex(b, addr, 16);
    Dl_info info{};
    if (addr == 0 || dladdr((void*)addr, &info) == 0 || !info.dli_fbase) {
        b.Append(StrL(" ???\n"));
        return;
    }
    RememberModule(info);
    b.AppendChar(' ');
    b.Append(BaseName(info.dli_fname));
    b.Append(StrL(" + "));
    AppendHex(b, addr - (uintptr_t)info.dli_fbase);
    if (info.dli_sname) {
        b.Append(StrL(" ("));
        b.Append(Str(info.dli_sname));
        b.Append(StrL(" + "));
        AppendDec(b, (i64)(addr - (uintptr_t)info.dli_saddr));
        b.AppendChar(')');
    }
    b.AppendChar('\n');
}

static void AppendStack(str::Builder& b, const Regs& r, bool tryLr) {
    uintptr_t frames[kMaxFrames];
    int n = WalkStack(r, frames, kMaxFrames, tryLr);
    for (int i = 0; i < n; i++) {
        AppendFrame(b, i, frames[i]);
    }
}

static void AppendThreadHeader(str::Builder& b, thread_t thread, bool isCrashed) {
    b.Append(StrL("\n--- thread "));
    AppendDec(b, (i64)thread);
    char name[kMaxThreadName] = {};
    pthread_t pt = pthread_from_mach_thread_np(thread);
    if (pt && pthread_getname_np(pt, name, sizeof(name)) == 0 && name[0]) {
        b.Append(StrL(" '"));
        b.Append(Str(name));
        b.AppendChar('\'');
    }
    b.Append(isCrashed ? StrL(" (crashed) ---\n") : StrL(" ---\n"));
}

// self and crashed (the same thread unless the Mach exception thread reports)
// are already in the report
static void AppendOtherThreads(str::Builder& b, thread_t self, thread_t crashed) {
    thread_act_array_t threads = nullptr;
    mach_msg_type_number_t nThreads = 0;
    if (task_threads(mach_task_self(), &threads, &nThreads) != KERN_SUCCESS) {
        return;
    }
    for (mach_msg_type_number_t i = 0; i < nThreads; i++) {
        thread_t t = threads[i];
        if (t != self && t != crashed && thread_suspend(t) == KERN_SUCCESS) {
            ThreadState state{};
            mach_msg_type_number_t count = kThreadStateCount;
            bool ok = thread_get_state(t, kThreadFlavor, (thread_state_t)&state, &count) == KERN_SUCCESS;
            uintptr_t frames[kMaxFrames];
            int n = ok ? WalkStack(RegsFromState(state), frames, kMaxFrames) : 0;
            // a debug report is not the end of the process. Resume before
            // symbolizing: dladdr, pthread_getname_np and malloc take locks t may hold
            thread_resume(t);
            if (ok) {
                AppendThreadHeader(b, t, false);
                for (int j = 0; j < n; j++) {
                    AppendFrame(b, j, frames[j]);
                }
            }
        }
        mach_port_deallocate(mach_task_self(), t);
    }
    vm_deallocate(mach_task_self(), (vm_address_t)threads, nThreads * sizeof(thread_t));
}

static bool FindUuid(const mach_header_64* hdr, u8* uuidOut) {
    if (hdr->magic != MH_MAGIC_64) {
        return false;
    }
    auto cmd = (const load_command*)(hdr + 1);
    for (u32 i = 0; i < hdr->ncmds; i++) {
        if (cmd->cmd == LC_UUID) {
            memcpy(uuidOut, ((const uuid_command*)cmd)->uuid, kUuidLen);
            return true;
        }
        cmd = (const load_command*)((const char*)cmd + cmd->cmdsize);
    }
    return false;
}

// "SumatraPDF 0x0000000104a00000 4C4C44F5-5555-3144-A1B2-... /path/to/SumatraPDF"
static void AppendModules(str::Builder& b) {
    b.Append(StrL("\n--- modules ---\n"));
    for (int i = 0; i < gModuleCount; i++) {
        const Module& m = gModules[i];
        b.Append(BaseName(m.path));
        b.AppendChar(' ');
        AppendHex(b, (uintptr_t)m.hdr, 16);
        b.AppendChar(' ');
        u8 uuid[kUuidLen];
        if (FindUuid(m.hdr, uuid)) {
            for (int j = 0; j < kUuidLen; j++) {
                if (j == 4 || j == 6 || j == 8 || j == 10) {
                    b.AppendChar('-');
                }
                b.AppendChar("0123456789ABCDEF"[uuid[j] >> 4]);
                b.AppendChar("0123456789ABCDEF"[uuid[j] & 0xf]);
            }
        } else {
            b.Append(StrL("(no uuid)"));
        }
        b.AppendChar(' ');
        b.Append(m.path ? Str(m.path) : StrL("???"));
        b.AppendChar('\n');
    }
}

// AppKit catches an Objective-C exception thrown while it draws or handles an
// event, and traps in +[NSApplication _crashOnException:]. By then the stack
// that threw is unwound and NSSetUncaughtExceptionHandler is never called, so
// the report would have neither the exception nor where it came from. An
// exception preprocessor runs at every @throw, before unwinding: remember the
// last one. It may have been caught and handled since, so the report says how
// long before the crash it was thrown.

constexpr int kMaxExcFrames = 64;

struct ObjcException {
    char name[128];
    char reason[1024];
    char thread[kMaxThreadName];
    uintptr_t frames[kMaxExcFrames];
    int nFrames;
    u64 count; // thrown since the start
    timespec when;
};

static ObjcException gLastObjcException;
// 1 while gLastObjcException is being written or read
static int gObjcExceptionBusy = 0;
static objc_exception_preprocessor gPrevExceptionPreprocessor = nullptr;

using MsgSendId = id (*)(id, SEL);
using MsgSendBoolId = ObjcBOOL (*)(id, SEL, id);

static bool IsKindOf(id obj, const char* className) {
    Class cls = objc_getClass(className);
    if (!obj || !cls) {
        return false;
    }
    return ((MsgSendBoolId)objc_msgSend)(obj, sel_registerName("isKindOfClass:"), (id)cls);
}

static void CopyCStr(char* dst, int cap, const char* src) {
    int n = 0;
    while (src && src[n] && n < cap - 1) {
        dst[n] = src[n];
        n++;
    }
    dst[n] = 0;
}

static void CopyNSString(char* dst, int cap, id s) {
    dst[0] = 0;
    if (!IsKindOf(s, "NSString")) {
        return;
    }
    auto cf = (CFStringRef)s;
    CFIndex used = 0;
    CFStringGetBytes(cf, CFRangeMake(0, CFStringGetLength(cf)), kCFStringEncodingUTF8, '?', false, (UInt8*)dst, cap - 1,
                     &used);
    dst[used] = 0;
}

NO_INLINE static void RecordObjcException(id exc) {
    ObjcException& e = gLastObjcException;
    e.count++;
    clock_gettime(CLOCK_MONOTONIC, &e.when);
    if (IsKindOf(exc, "NSException")) {
        CopyNSString(e.name, sizeof(e.name), ((MsgSendId)objc_msgSend)(exc, sel_registerName("name")));
        CopyNSString(e.reason, sizeof(e.reason), ((MsgSendId)objc_msgSend)(exc, sel_registerName("reason")));
    } else {
        // @throw takes any object
        CopyCStr(e.name, sizeof(e.name), exc ? object_getClassName(exc) : "nil");
        e.reason[0] = 0;
    }
    e.thread[0] = 0;
    if (pthread_main_np()) {
        CopyCStr(e.thread, sizeof(e.thread), "main");
    } else {
        pthread_getname_np(pthread_self(), e.thread, sizeof(e.thread));
    }
    // drop this function and ObjcExceptionPreprocessor: the stack starts at objc_exception_throw
    constexpr int kOwnFrames = 2;
    void* frames[kMaxExcFrames + kOwnFrames];
    int n = backtrace(frames, kMaxExcFrames + kOwnFrames);
    e.nFrames = 0;
    for (int i = kOwnFrames; i < n; i++) {
        e.frames[e.nFrames++] = (uintptr_t)frames[i];
    }
}

NO_INLINE static id ObjcExceptionPreprocessor(id exc) {
    // an exception thrown on another thread at the same moment is not recorded
    if (__sync_bool_compare_and_swap(&gObjcExceptionBusy, 0, 1)) {
        RecordObjcException(exc);
        __sync_lock_release(&gObjcExceptionBusy);
    }
    // CoreFoundation's preprocessor fills in -callStackReturnAddresses
    return gPrevExceptionPreprocessor ? gPrevExceptionPreprocessor(exc) : exc;
}

void MacInstallExceptionHooks() {
    static bool installed = false;
    if (installed) {
        return;
    }
    installed = true;
    gPrevExceptionPreprocessor = objc_setExceptionPreprocessor(ObjcExceptionPreprocessor);
}

// a thread in the middle of RecordObjcException gets a moment to finish; after
// that the record is read anyway, a torn one beats none
static bool LockObjcException() {
    timespec wait{0, 1000 * 1000};
    for (int i = 0; i < 50; i++) {
        if (__sync_bool_compare_and_swap(&gObjcExceptionBusy, 0, 1)) {
            return true;
        }
        nanosleep(&wait, nullptr);
    }
    return false;
}

static i64 MsSince(const timespec& t) {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (i64)(now.tv_sec - t.tv_sec) * 1000 + (now.tv_nsec - t.tv_nsec) / (1000 * 1000);
}

// "ObjcException: NSInternalInconsistencyException: <reason>"
static void AppendObjcExceptionSummary(str::Builder& b) {
    ObjcException& e = gLastObjcException;
    if (e.count == 0) {
        return;
    }
    b.Append(StrL("ObjcException: "));
    b.Append(Str(e.name));
    if (e.reason[0]) {
        b.Append(StrL(": "));
        b.Append(Str(e.reason));
    }
    b.Append(StrL(" ("));
    AppendDec(b, MsSince(e.when));
    b.Append(StrL(" ms before the report, "));
    AppendDec(b, (i64)e.count);
    b.Append(StrL(" thrown in all)\n"));
}

static void AppendObjcExceptionStack(str::Builder& b) {
    ObjcException& e = gLastObjcException;
    if (e.count == 0) {
        return;
    }
    b.Append(StrL("\n--- last Objective-C exception, thrown on thread"));
    if (e.thread[0]) {
        b.Append(StrL(" '"));
        b.Append(Str(e.thread));
        b.AppendChar('\'');
    }
    b.Append(StrL(" ---\n"));
    for (int i = 0; i < e.nFrames; i++) {
        AppendFrame(b, i, e.frames[i]);
    }
}

// Libraries leave a message for Apple's crash reporter in their __crash_info
// section before they abort: libc++abi the uncaught C++ exception, libobjc
// its fatal errors, libmalloc heap corruption, AppKit the exception it is
// crashing on. Apple's .ips calls it "Application Specific Information".
struct CrashInfoAnnotations {
    u64 version;
    u64 message;
    u64 signatureString;
    u64 backtrace;
    u64 message2;
    u64 thread;
    u64 dialogMode;
    u64 abortCause; // version 5 and later
};

// the version that added abortCause; older sections end before it
constexpr u64 kCrashInfoAbortCauseVersion = 5;
constexpr unsigned long kCrashInfoMinSize = 5 * sizeof(u64);

constexpr int kMaxCrashInfoMsg = 4096;
constexpr uintptr_t kPageSize = 4096;

// a C string in memory that may be gone, read without faulting
static void AppendCStrAt(str::Builder& b, uintptr_t addr) {
    char buf[256];
    int total = 0;
    while (total < kMaxCrashInfoMsg) {
        size_t n = sizeof(buf);
        size_t toPageEnd = kPageSize - (addr % kPageSize);
        if (n > toPageEnd) {
            n = toPageEnd;
        }
        if (!ReadMem(addr, buf, n)) {
            return;
        }
        for (size_t i = 0; i < n; i++) {
            if (buf[i] == 0) {
                b.Append(Str(buf, (int)i));
                return;
            }
        }
        b.Append(Str(buf, (int)n));
        addr += n;
        total += (int)n;
    }
}

static bool AppendCrashInfoField(str::Builder& b, const char* image, Str field, u64 addr, bool any) {
    if (addr == 0) {
        return any;
    }
    if (!any) {
        b.Append(StrL("\n--- application specific information ---\n"));
    }
    b.Append(BaseName(image));
    b.AppendChar(' ');
    b.Append(field);
    b.Append(StrL(": "));
    AppendCStrAt(b, (uintptr_t)addr);
    b.AppendChar('\n');
    return true;
}

static void AppendCrashInfo(str::Builder& b) {
    bool any = false;
    u32 n = _dyld_image_count();
    for (u32 i = 0; i < n; i++) {
        auto hdr = (const mach_header_64*)_dyld_get_image_header(i);
        if (!hdr) {
            continue;
        }
        unsigned long size = 0;
        u8* p = getsectiondata(hdr, "__DATA", "__crash_info", &size);
        if (!p) {
            p = getsectiondata(hdr, "__DATA_DIRTY", "__crash_info", &size);
        }
        if (!p || size < kCrashInfoMinSize) {
            continue;
        }
        CrashInfoAnnotations a{};
        size_t toRead = size < sizeof(a) ? (size_t)size : sizeof(a);
        if (!ReadMem((uintptr_t)p, &a, toRead)) {
            continue;
        }
        const char* image = _dyld_get_image_name(i);
        any = AppendCrashInfoField(b, image, StrL("message"), a.message, any);
        any = AppendCrashInfoField(b, image, StrL("message2"), a.message2, any);
        any = AppendCrashInfoField(b, image, StrL("signature"), a.signatureString, any);
        any = AppendCrashInfoField(b, image, StrL("backtrace"), a.backtrace, any);
        if (a.version >= kCrashInfoAbortCauseVersion && toRead == sizeof(a) && a.abortCause != 0) {
            if (!any) {
                b.Append(StrL("\n--- application specific information ---\n"));
                any = true;
            }
            b.Append(BaseName(image));
            b.Append(StrL(" abort cause: "));
            AppendHex(b, a.abortCause);
            b.AppendChar('\n');
        }
    }
}

// A crash the Mach exception thread is reporting (see MachExceptionThread).
// thread is 0 otherwise.
struct MachCrash {
    thread_t thread;
    ThreadState state;
    exception_type_t exception;
    i64 code[2];
};

static MachCrash gMachCrash;

static Str MachExceptionName(exception_type_t exc) {
    switch (exc) {
        case EXC_BAD_ACCESS:
            return StrL("EXC_BAD_ACCESS");
        case EXC_BAD_INSTRUCTION:
            return StrL("EXC_BAD_INSTRUCTION");
        case EXC_ARITHMETIC:
            return StrL("EXC_ARITHMETIC");
        case EXC_BREAKPOINT:
            return StrL("EXC_BREAKPOINT");
    }
    return StrL("EXC_?");
}

// "MachException: EXC_BAD_ACCESS (1) code 0x1 addr 0x0"
static void AppendMachException(str::Builder& b) {
    if (!gMachCrash.thread) {
        return;
    }
    b.Append(StrL("MachException: "));
    b.Append(MachExceptionName(gMachCrash.exception));
    b.Append(StrL(" ("));
    AppendDec(b, gMachCrash.exception);
    b.Append(StrL(") code "));
    AppendHex(b, (u64)gMachCrash.code[0]);
    b.Append(gMachCrash.exception == EXC_BAD_ACCESS ? StrL(" addr ") : StrL(" subcode "));
    AppendHex(b, (u64)gMachCrash.code[1]);
    b.AppendChar('\n');
}

// Firefox annotates crashes with uptime and memory: an out-of-memory crash
// looks like any other null dereference without them. All of it is Mach and
// sysctl calls, which don't allocate.

static timespec gStartTime{};

void MacRecordStartTime() {
    clock_gettime(CLOCK_MONOTONIC, &gStartTime);
}

constexpr u64 kMB = 1024 * 1024;

// "Uptime: 3721 s"
// "ProcessMemory: footprint 812 MB, resident 640 MB"
// "SystemMemory: free 120 MB, inactive 900 MB, purgeable 30 MB, compressed 2048 MB, swap used 512 MB of 2048 MB,
// pressure 2"
static void AppendProcessState(str::Builder& b) {
    if (gStartTime.tv_sec != 0) {
        b.Append(StrL("Uptime: "));
        AppendDec(b, MsSince(gStartTime) / 1000);
        b.Append(StrL(" s\n"));
    }

    task_vm_info_data_t vm{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vm, &count) == KERN_SUCCESS) {
        b.Append(StrL("ProcessMemory: footprint "));
        AppendDec(b, (i64)(vm.phys_footprint / kMB));
        b.Append(StrL(" MB, resident "));
        AppendDec(b, (i64)(vm.resident_size / kMB));
        b.Append(StrL(" MB\n"));
    }

    vm_statistics64_data_t st{};
    count = HOST_VM_INFO64_COUNT;
    mach_port_t host = mach_host_self();
    bool haveStats = host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&st, &count) == KERN_SUCCESS;
    vm_size_t pageSize = 0;
    if (host_page_size(host, &pageSize) != KERN_SUCCESS) {
        pageSize = kPageSize;
    }
    mach_port_deallocate(mach_task_self(), host);
    if (!haveStats) {
        return;
    }
    auto pagesMB = [&](u64 pages) { return (i64)(pages * pageSize / kMB); };
    b.Append(StrL("SystemMemory: free "));
    AppendDec(b, pagesMB(st.free_count));
    b.Append(StrL(" MB, inactive "));
    AppendDec(b, pagesMB(st.inactive_count));
    b.Append(StrL(" MB, purgeable "));
    AppendDec(b, pagesMB(st.purgeable_count));
    b.Append(StrL(" MB, compressed "));
    AppendDec(b, pagesMB(st.compressor_page_count));
    b.Append(StrL(" MB"));
    xsw_usage swap{};
    size_t size = sizeof(swap);
    if (sysctlbyname("vm.swapusage", &swap, &size, nullptr, 0) == 0) {
        b.Append(StrL(", swap used "));
        AppendDec(b, (i64)(swap.xsu_used / kMB));
        b.Append(StrL(" MB of "));
        AppendDec(b, (i64)(swap.xsu_total / kMB));
        b.Append(StrL(" MB"));
    }
    // 1 normal, 2 warning, 4 critical
    int pressure = 0;
    size = sizeof(pressure);
    if (sysctlbyname("kern.memorystatus_vm_pressure_level", &pressure, &size, nullptr, 0) == 0) {
        b.Append(StrL(", pressure "));
        AppendDec(b, pressure);
    }
    b.AppendChar('\n');
}

static void AppendReg(str::Builder& b, const char* name, u64 v, int* col) {
    b.Append(Str(name));
    int n = (int)strlen(name);
    do {
        b.AppendChar(' ');
        n++;
    } while (n < 4);
    AppendHex(b, v, 16);
    *col += 1;
    b.AppendChar(*col % 4 == 0 ? '\n' : ' ');
}

// all general registers of the crashed thread: which one held the bad pointer
static void AppendRegisters(str::Builder& b, const ThreadState& s) {
    b.Append(StrL("\n--- registers ---\n"));
    int col = 0;
#if defined(__arm64__)
    char name[8];
    for (int i = 0; i < 29; i++) {
        name[0] = 'x';
        int n = 1;
        if (i >= 10) {
            name[n++] = (char)('0' + i / 10);
        }
        name[n++] = (char)('0' + i % 10);
        name[n] = 0;
        AppendReg(b, name, s.__x[i], &col);
    }
    AppendReg(b, "fp", (u64)arm_thread_state64_get_fp(s), &col);
    AppendReg(b, "lr", (u64)arm_thread_state64_get_lr(s), &col);
    AppendReg(b, "sp", (u64)arm_thread_state64_get_sp(s), &col);
    AppendReg(b, "pc", (u64)arm_thread_state64_get_pc(s), &col);
    AppendReg(b, "cpsr", s.__cpsr, &col);
#else
    AppendReg(b, "rax", s.__rax, &col);
    AppendReg(b, "rbx", s.__rbx, &col);
    AppendReg(b, "rcx", s.__rcx, &col);
    AppendReg(b, "rdx", s.__rdx, &col);
    AppendReg(b, "rdi", s.__rdi, &col);
    AppendReg(b, "rsi", s.__rsi, &col);
    AppendReg(b, "rbp", s.__rbp, &col);
    AppendReg(b, "rsp", s.__rsp, &col);
    AppendReg(b, "r8", s.__r8, &col);
    AppendReg(b, "r9", s.__r9, &col);
    AppendReg(b, "r10", s.__r10, &col);
    AppendReg(b, "r11", s.__r11, &col);
    AppendReg(b, "r12", s.__r12, &col);
    AppendReg(b, "r13", s.__r13, &col);
    AppendReg(b, "r14", s.__r14, &col);
    AppendReg(b, "r15", s.__r15, &col);
    AppendReg(b, "rip", s.__rip, &col);
    AppendReg(b, "rflags", s.__rflags, &col);
#endif
    if (col % 4 != 0) {
        b.AppendChar('\n');
    }
}

constexpr int kStackDumpBytes = 1024;
constexpr int kStackDumpLine = 32;

// The top of the crashed thread's stack, from sp. Breakpad saves the stack
// memory of every thread so a stack can be scanned for return addresses when
// the frame pointer chain is broken; this keeps the part that matters most.
// "0x000000016d98bff0: 0x0000000104a1b2c4 0x0000000000000000 ..."
static void AppendStackMemory(str::Builder& b, uintptr_t sp) {
    if (sp == 0) {
        return;
    }
    b.Append(StrL("\n--- stack memory from sp ---\n"));
    for (int off = 0; off < kStackDumpBytes; off += kStackDumpLine) {
        u64 line[kStackDumpLine / sizeof(u64)];
        if (!ReadMem(sp + off, line, sizeof(line))) {
            break;
        }
        AppendHex(b, sp + off, 16);
        b.AppendChar(':');
        for (u64 v : line) {
            b.AppendChar(' ');
            AppendHex(b, v, 16);
        }
        b.AppendChar('\n');
    }
}

static Str SignalName(int sig) {
    switch (sig) {
        case SIGSEGV:
            return StrL("SIGSEGV");
        case SIGBUS:
            return StrL("SIGBUS");
        case SIGILL:
            return StrL("SIGILL");
        case SIGFPE:
            return StrL("SIGFPE");
        case SIGABRT:
            return StrL("SIGABRT");
        case SIGTRAP:
            return StrL("SIGTRAP");
    }
    return StrL("signal");
}

// "Signal: SIGSEGV (11) code 2 addr 0x0"
void MacAppendSignalInfo(str::Builder& b, int sig, void* sigInfo) {
    auto si = (siginfo_t*)sigInfo;
    b.Append(StrL("Signal: "));
    b.Append(SignalName(sig));
    b.Append(StrL(" ("));
    AppendDec(b, sig);
    b.AppendChar(')');
    if (si) {
        b.Append(StrL(" code "));
        AppendDec(b, si->si_code);
        b.Append(StrL(" addr "));
        AppendHex(b, (uintptr_t)si->si_addr);
    }
    b.AppendChar('\n');
    AppendMachException(b);
    AppendProcessState(b);
    bool locked = LockObjcException();
    AppendObjcExceptionSummary(b);
    if (locked) {
        __sync_lock_release(&gObjcExceptionBusy);
    }
}

// Stacks of all threads, the calling one first. uctx is the signal handler's
// ucontext_t, so that the stack is the fault's and not the handler's; null
// for a debug report, which walks from the caller.
NO_INLINE void MacAppendStacks(str::Builder& b, void* uctx) {
    gModuleCount = 0;
    Regs regs{};
    thread_t self = mach_thread_self();
    thread_t crashed = self;
    bool isCrash = uctx != nullptr;
    ThreadState state{};
    if (gMachCrash.thread) {
        crashed = gMachCrash.thread;
        state = gMachCrash.state;
        regs = RegsFromState(state);
        isCrash = true;
    } else if (uctx) {
        state = ((ucontext_t*)uctx)->uc_mcontext->__ss;
        regs = RegsFromState(state);
    } else {
        regs.pc = (uintptr_t)__builtin_return_address(0);
        // our frame record holds the caller's fp, which pairs with that pc
        regs.fp = *(uintptr_t*)__builtin_frame_address(0);
    }
    AppendThreadHeader(b, crashed, isCrash);
    AppendStack(b, regs, isCrash);
    if (isCrash) {
        AppendRegisters(b, state);
        AppendStackMemory(b, regs.sp);
        bool locked = LockObjcException();
        AppendObjcExceptionStack(b);
        if (locked) {
            __sync_lock_release(&gObjcExceptionBusy);
        }
        AppendCrashInfo(b);
    }
    AppendOtherThreads(b, self, crashed);
    mach_port_deallocate(mach_task_self(), self);
    AppendModules(b);
}

// Signals run the handler on the thread that crashed. A thread that overflowed
// its stack has no room for it (sigaltstack covers only the thread that set
// it), so the process died without a report. Like Breakpad, take the crash as
// a Mach exception instead, on a thread of our own with a healthy stack, while
// the crashed thread waits for the reply. The reply is "not handled", so the
// kernel goes on to raise the signal; SignalHandler sees the crash was
// reported and only ends the process. abort() is a signal, not a Mach
// exception: it still goes through SignalHandler.

constexpr exception_mask_t kMachExceptionMask =
    EXC_MASK_BAD_ACCESS | EXC_MASK_BAD_INSTRUCTION | EXC_MASK_ARITHMETIC | EXC_MASK_BREAKPOINT;

// the ports in place before ours, restored before reporting so that a crash
// while reporting goes to the signal handler instead of to this, busy, thread
struct PrevExceptionPorts {
    mach_msg_type_number_t count;
    exception_mask_t masks[EXC_TYPES_COUNT];
    mach_port_t ports[EXC_TYPES_COUNT];
    exception_behavior_t behaviors[EXC_TYPES_COUNT];
    thread_state_flavor_t flavors[EXC_TYPES_COUNT];
};

static PrevExceptionPorts gPrevPorts;
static mach_port_t gExceptionPort = MACH_PORT_NULL;
// the thread whose crash was reported from the exception thread
static thread_t gMachReportedThread = 0;

// mach_exception_raise (EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES), as MIG lays it out
#pragma pack(push, 4)
struct MachExceptionRequest {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t thread;
    mach_msg_port_descriptor_t task;
    NDR_record_t ndr;
    exception_type_t exception;
    mach_msg_type_number_t codeCount;
    i64 code[2];
    // room for the trailer the kernel appends
    mach_msg_trailer_t trailer;
    char pad[512];
};

struct MachExceptionReply {
    mach_msg_header_t header;
    NDR_record_t ndr;
    kern_return_t retCode;
};
#pragma pack(pop)

constexpr mach_msg_id_t kMachExceptionRaiseId = 2405;

static void RestorePrevExceptionPorts() {
    for (mach_msg_type_number_t i = 0; i < gPrevPorts.count; i++) {
        task_set_exception_ports(mach_task_self(), gPrevPorts.masks[i], gPrevPorts.ports[i], gPrevPorts.behaviors[i],
                                 gPrevPorts.flavors[i]);
    }
    if (gPrevPorts.count == 0) {
        task_set_exception_ports(mach_task_self(), kMachExceptionMask, MACH_PORT_NULL, EXCEPTION_DEFAULT,
                                 THREAD_STATE_NONE);
    }
}

bool PosixTryTakeReportSlot();
void PosixReportCrashOfOtherThread(int sig);

static int SignalForMachException(exception_type_t exc, i64 code) {
    switch (exc) {
        case EXC_BAD_ACCESS:
            return code == KERN_INVALID_ADDRESS ? SIGSEGV : SIGBUS;
        case EXC_BAD_INSTRUCTION:
            return SIGILL;
        case EXC_ARITHMETIC:
            return SIGFPE;
    }
    return SIGTRAP;
}

static void ReplyToException(const MachExceptionRequest& req) {
    MachExceptionReply rep{};
    rep.header.msgh_bits = MACH_MSGH_BITS(MACH_MSGH_BITS_REMOTE(req.header.msgh_bits), 0);
    rep.header.msgh_remote_port = req.header.msgh_remote_port;
    rep.header.msgh_local_port = MACH_PORT_NULL;
    rep.header.msgh_size = sizeof(rep);
    rep.header.msgh_id = req.header.msgh_id + 100;
    rep.ndr = NDR_record;
    // not handled: the kernel goes on to the host port and the signal
    rep.retCode = KERN_FAILURE;
    mach_msg(&rep.header, MACH_SEND_MSG, sizeof(rep), 0, MACH_PORT_NULL, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
}

static void* MachExceptionThread(void*) {
    pthread_setname_np("CrashHandler");
    for (;;) {
        MachExceptionRequest req{};
        kern_return_t kr = mach_msg(&req.header, MACH_RCV_MSG | MACH_RCV_LARGE, 0, sizeof(req), gExceptionPort,
                                    MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
        if (kr != KERN_SUCCESS || req.header.msgh_id != kMachExceptionRaiseId) {
            continue;
        }
        RestorePrevExceptionPorts();
        thread_t crashed = req.thread.name;
        ThreadState state{};
        mach_msg_type_number_t count = kThreadStateCount;
        // Don't wait for a report being written: its thread may be the one
        // that crashed, waiting for our reply. SignalHandler takes the crash,
        // as it did before this thread existed.
        if (thread_get_state(crashed, kThreadFlavor, (thread_state_t)&state, &count) == KERN_SUCCESS &&
            PosixTryTakeReportSlot()) {
            gMachCrash.state = state;
            gMachCrash.exception = req.exception;
            gMachCrash.code[0] = req.codeCount > 0 ? req.code[0] : 0;
            gMachCrash.code[1] = req.codeCount > 1 ? req.code[1] : 0;
            gMachCrash.thread = crashed;
            PosixReportCrashOfOtherThread(SignalForMachException(req.exception, gMachCrash.code[0]));
            __atomic_store_n(&gMachReportedThread, crashed, __ATOMIC_SEQ_CST);
        }
        ReplyToException(req);
        // our ports are gone: the next exception, if any, is someone else's
        return nullptr;
    }
}

// true on the thread whose crash the exception thread already reported
bool MacCrashAlreadyReported() {
    thread_t reported = __atomic_load_n(&gMachReportedThread, __ATOMIC_SEQ_CST);
    if (!reported) {
        return false;
    }
    thread_t self = mach_thread_self();
    mach_port_deallocate(mach_task_self(), self);
    return self == reported;
}

void MacInstallMachExceptionHandler() {
    if (gExceptionPort != MACH_PORT_NULL) {
        return;
    }
    mach_port_t task = mach_task_self();
    if (mach_port_allocate(task, MACH_PORT_RIGHT_RECEIVE, &gExceptionPort) != KERN_SUCCESS) {
        gExceptionPort = MACH_PORT_NULL;
        return;
    }
    if (mach_port_insert_right(task, gExceptionPort, gExceptionPort, MACH_MSG_TYPE_MAKE_SEND) != KERN_SUCCESS) {
        return;
    }
    gPrevPorts.count = EXC_TYPES_COUNT;
    if (task_get_exception_ports(task, kMachExceptionMask, gPrevPorts.masks, &gPrevPorts.count, gPrevPorts.ports,
                                 gPrevPorts.behaviors, gPrevPorts.flavors) != KERN_SUCCESS) {
        gPrevPorts.count = 0;
    }
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    int err = pthread_create(&thread, &attr, MachExceptionThread, nullptr);
    pthread_attr_destroy(&attr);
    if (err != 0) {
        return;
    }
    task_set_exception_ports(task, kMachExceptionMask, gExceptionPort,
                             (exception_behavior_t)(EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES), THREAD_STATE_NONE);
}

void MacUninstallMachExceptionHandler() {
    if (gExceptionPort != MACH_PORT_NULL) {
        RestorePrevExceptionPorts();
    }
}

static TempStr SysctlStrTemp(const char* name) {
    char buf[256] = {};
    size_t size = sizeof(buf) - 1;
    if (sysctlbyname(name, buf, &size, nullptr, 0) != 0) {
        return {};
    }
    return str::DupTemp(Str(buf));
}

TempStr MacSysInfoTemp() {
    str::Builder b(GetTempArena());
    b.Append(fmt("Os: macOS %s (%s)\n", SysctlStrTemp("kern.osproductversion"), SysctlStrTemp("kern.osversion")));
    b.Append(fmt("Arch: %s\n", StrL(kArchName)));
    b.Append(fmt("Machine: %s\n", SysctlStrTemp("hw.model")));
    b.Append(fmt("Cpu: %s\n", SysctlStrTemp("machdep.cpu.brand_string")));
    u64 memSize = 0;
    size_t size = sizeof(memSize);
    if (sysctlbyname("hw.memsize", &memSize, &size, nullptr, 0) == 0) {
        b.Append(fmt("Memory: %d MB\n", (int)(memSize / (1024 * 1024))));
    }
    return ToStr(b);
}

static CFStringRef ToCFString(Str s) {
    return CFStringCreateWithBytes(nullptr, (const UInt8*)s.s, len(s), kCFStringEncodingUTF8, false);
}

// A system alert: unlike a gpui dialog it needs no window or frame loop, which
// a crashed process doesn't have. Returns true if otherButton was pressed.
bool MacCrashAlert(Str title, Str msg, Str otherButton, int timeoutSecs) {
    CFStringRef cfTitle = ToCFString(title);
    CFStringRef cfMsg = ToCFString(msg);
    CFStringRef cfOther = ToCFString(otherButton);
    CFOptionFlags rsp = 0;
    SInt32 err = CFUserNotificationDisplayAlert(timeoutSecs, kCFUserNotificationStopAlertLevel, nullptr, nullptr,
                                                nullptr, cfTitle, cfMsg, nullptr, cfOther, nullptr, &rsp);
    if (cfTitle) {
        CFRelease(cfTitle);
    }
    if (cfMsg) {
        CFRelease(cfMsg);
    }
    if (cfOther) {
        CFRelease(cfOther);
    }
    return err == 0 && (rsp & 3) == kCFUserNotificationAlternateResponse;
}
