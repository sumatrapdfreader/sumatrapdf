/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD */

#include "base/Base.h"
#if !OS_WASM
#include <dlfcn.h>
#include <execinfo.h>
#endif
#include "base/File.h"
#include "base/DbgHelpDyn.h"

namespace dbghelp {

bool Initialize(WStr /*symPath*/, bool /*force*/) {
    return true;
}

bool HasSymbols() {
    return false;
}

void GetAddressInfo(str::Builder& s, DWORD64 addr, bool /*compact*/) {
    void* p = reinterpret_cast<void*>((uintptr_t)addr);
    s.Append(fmt("%p\n", p));
}

bool AppendRawCallstack(str::Builder& s) {
#if OS_WASM
    (void)s;
    return false;
#else
    void* frames[32];
    int n = backtrace(frames, dimof(frames));
    for (int i = 1; i < n; i++) {
        auto address = (u64)(uintptr_t)frames[i];
        Dl_info info{};
        if (dladdr(frames[i], &info) && info.dli_fbase && info.dli_fname) {
            Str name = path::GetBaseNameTemp(Str(info.dli_fname));
            u64 offset = address - (uintptr_t)info.dli_fbase;
            s.Append(fmt("  %s+0x%llx (pc=0x%llx)\n", name, offset, address));
        } else {
            s.Append(fmt("  unknown (pc=0x%llx)\n", address));
        }
    }
    return n > 1;
#endif
}

void WriteMiniDump(WStr /*crashDumpFilePath*/, MINIDUMP_EXCEPTION_INFORMATION* /*mei*/, bool /*fullDump*/,
                   Str /*comment*/) {}

int GetSuspendedThreadCallstackAddrs(ThreadHandle /*hThread*/, u64* /*addrs*/, int /*maxAddrs*/) {
    return 0;
}

bool GetCurrentThreadCallstack(str::Builder& /*s*/) {
    return false;
}

TempStr GetCurrentThreadCallstackTemp() {
    return {};
}

void GetExceptionInfo(str::Builder& /*s*/, EXCEPTION_POINTERS* /*excPointers*/) {}

} // namespace dbghelp
