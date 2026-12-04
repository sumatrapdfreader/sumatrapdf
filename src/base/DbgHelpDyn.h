/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD */

namespace dbghelp {

bool Initialize(WStr symPath, bool force);
bool HasSymbols();
void GetAddressInfo(str::Builder& s, DWORD64 addr, bool compact);
bool AppendRawCallstack(str::Builder& s);
#if OS_WIN
void AppendRawFrame(str::Builder& s, u64 address);
#endif
void WriteMiniDump(WStr crashDumpFilePath, MINIDUMP_EXCEPTION_INFORMATION* mei, bool fullDump, Str comment = {});
int GetSuspendedThreadCallstackAddrs(ThreadHandle hThread, u64* addrs, int maxAddrs);
bool GetCurrentThreadCallstack(str::Builder& s);
TempStr GetCurrentThreadCallstackTemp();
void GetExceptionInfo(str::Builder& s, EXCEPTION_POINTERS* excPointers);

} // namespace dbghelp
