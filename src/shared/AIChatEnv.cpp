/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// How the AI chat starts a CLI: where to find it, how to name it on a command
// line and the environment it gets. Shared by orig's and ng's process launchers
// (AIChatCommon.cpp, ng/AIChatProcess.cpp); much of it learned in Sumatra File
// Manager's AI chat.

#include "base/Base.h"
#include "base/CmdLineArgs.h"
#include "base/File.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "AIChatTypes.h"
#include "AIChatCommon.h"

#include "SumatraLog.h"

TempStr AIChatCliPathOverrideTemp(Str envVar) {
    TempStr path = GetEnvVariableTemp(envVar);
    if (len(path) == 0 || !path::IsAbsolute(path) || !file::Exists(path)) {
        return {};
    }
    return path;
}

// npm's cmd-shim ends with: "%_prog%" "%dp0%\node_modules\pkg\cli.js" %*
// (or, for a native package, just "%dp0%\node_modules\pkg\bin\x.exe" %*).
// Returns the command line prefix that runs the same thing without cmd.exe,
// or an empty string if the shim isn't in that form.
TempStr AIChatResolveCmdShimTemp(Str shimPath, Str shimContent, Str nodeExe) {
    Str marker = StrL("\"%dp0%\\");
    int start = -1;
    for (int i = str::IndexOf(shimContent, marker); i >= 0;) {
        start = i;
        Str rest = Str(shimContent.s + i + 1, len(shimContent) - i - 1);
        int next = str::IndexOf(rest, marker);
        i = next < 0 ? -1 : i + 1 + next;
    }
    if (start < 0) {
        return {};
    }
    Str target = Str(shimContent.s + start + len(marker), len(shimContent) - start - len(marker));
    int end = str::IndexOfChar(target, '"');
    if (end <= 0) {
        return {};
    }
    target = Str(target.s, end);
    TempStr dir = path::GetDirTemp(shimPath);
    TempStr targetPath = path::JoinTemp(dir, target);
    if (str::EndsWithI(targetPath, StrL(".exe"))) {
        return QuoteCmdLineArgTemp(targetPath);
    }
    if (!str::EndsWithI(targetPath, StrL(".js")) && !str::EndsWithI(targetPath, StrL(".mjs")) &&
        !str::EndsWithI(targetPath, StrL(".cjs"))) {
        return {};
    }
    // the shim prefers a node.exe next to itself, then the one on PATH
    TempStr node = path::JoinTemp(dir, StrL("node.exe"));
    if (!file::Exists(node)) {
        node = str::DupTemp(nodeExe);
    }
    if (len(node) == 0) {
        return {};
    }
    return fmt("%s %s", QuoteCmdLineArgTemp(node), QuoteCmdLineArgTemp(targetPath));
}

TempStr AIChatExeCmdTemp(Str exePath) {
#if OS_WIN
    if (str::EndsWithI(exePath, StrL(".cmd"))) {
        Str content = file::ReadFile(exePath);
        TempStr nodeExe;
        WCHAR pathW[MAX_PATH];
        if (SearchPathW(nullptr, L"node.exe", nullptr, MAX_PATH, pathW, nullptr) > 0) {
            nodeExe = ToUtf8Temp(pathW);
        }
        TempStr res = AIChatResolveCmdShimTemp(exePath, content, nodeExe);
        str::Free(content);
        if (len(res) > 0) {
            return res;
        }
        logf("AIChatExeCmdTemp: couldn't resolve npm shim '%s', running it through cmd.exe\n", exePath);
    }
#endif
    return QuoteCmdLineArgTemp(exePath);
}

#if OS_POSIX
extern char** environ;
#endif

void AIChatChildEnv(StrVec& out) {
    static const Str kOverrides[] = {
        StrL("NO_COLOR=1"),
        StrL("AGY_CLI_DISABLE_AUTO_UPDATE=true"),
        // Grok otherwise seeds its Auto permission mode from ~/.claude/settings.json's
        // defaultMode, so the panel's "Always Approve" checkbox must be what decides
        StrL("GROK_AUTO_PERMISSION_MODE=0"),
        StrL("GROK_DEFAULT_PERMISSION_MODE=ask"),
    };
    // a nested CLI would think it runs inside the Claude Code session that started us
    static const Str kRemoved[] = {StrL("CLAUDECODE"), StrL("CLAUDE_CODE_ENTRYPOINT")};
    auto keep = [&](Str entry) {
        // start at 1: Windows has per-drive cwd entries like "=C:=C:\\dir"
        int eq = len(entry) > 1 ? str::IndexOfChar(Str(entry.s + 1, len(entry) - 1), '=') : -1;
        if (eq < 0) {
            return true;
        }
        Str key = Str(entry.s, eq + 1);
        for (Str k : kRemoved) {
            if (str::EqI(key, k)) {
                return false;
            }
        }
        for (Str o : kOverrides) {
            if (str::StartsWithI(o, key) && o.s[len(key)] == '=') {
                return false;
            }
        }
        return true;
    };
#if OS_WIN
    WCHAR* block = GetEnvironmentStringsW();
    for (WCHAR* p = block; p && *p; p += wcslen(p) + 1) {
        TempStr entry = ToUtf8Temp(WStr(p));
        if (keep(entry)) {
            out.Append(entry);
        }
    }
    if (block) {
        FreeEnvironmentStringsW(block);
    }
#elif OS_POSIX
    for (char** p = environ; p && *p; p++) {
        if (keep(Str(*p))) {
            out.Append(Str(*p));
        }
    }
#endif
    for (Str o : kOverrides) {
        out.Append(o);
    }
}

#if OS_WIN
WCHAR* AIChatChildEnvBlockTemp() {
    StrVec env;
    AIChatChildEnv(env);
    // CreateProcess wants the block sorted by name, case-insensitively
    SortNoCase(&env);
    str::Builder block;
    for (Str entry : env) {
        block.Append(entry);
        block.AppendChar(0);
    }
    block.AppendChar(0);
    WStr w = ToWStrTemp(ToStr(block));
    return (WCHAR*)w.s;
}
#endif
