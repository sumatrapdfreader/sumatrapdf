/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/CmdLineArgs.h"
#include "base/DirScan.h"
#include "base/File.h"
#include "base/JsonParser.h"
#if OS_WIN
#include "base/AutoWin.h"
#elif !OS_WASM
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

#include "Ocr.h"
#include "SumatraLog.h"

#if !OS_WASM

constexpr int kExternalOcrMs = 120000;
constexpr int kOcrPollMs = 30;
constexpr int kExternalOcrMaxSide = 4096;
constexpr int kExternalOcrMaxOutput = 8 * 1024 * 1024;
constexpr int kExternalOcrMaxError = 2048;
static Mutex gExternalOcrLock;
static StrVec gExternalOcrPaths;
static ThreadHandle gOcrProbeThread;
static AtomicInt gStopOcrProbe;

static int ExternalOcrIndex(OcrBackend backend) {
    return backend == OcrBackend::RapidOcr ? 0 : 1;
}

TempStr ExternalOcrPathTemp(OcrBackend backend) {
    ScopedMutex lock(&gExternalOcrLock);
    int idx = ExternalOcrIndex(backend);
    return idx < len(gExternalOcrPaths) ? str::DupTemp(gExternalOcrPaths[idx]) : Str{};
}

static bool OcrChildRunning(u64 deadline, AtomicInt* cancelled) {
    return GetTickCount64() < deadline && !(cancelled && AtomicIntGet(cancelled));
}

template <size_t N>
static bool RunOcrProcess(Str exe, const Str (&args)[N], int timeout, AtomicInt* cancelled) {
    const u64 deadline = GetTickCount64() + timeout;
    if (!OcrChildRunning(deadline, cancelled)) {
        return false;
    }
#if OS_WIN
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    AutoCloseHandle nullFile(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                         &security, OPEN_EXISTING, 0, nullptr));
    if (!nullFile.IsValid()) {
        return false;
    }
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    auto attrs = (LPPROC_THREAD_ATTRIBUTE_LIST)AllocArrayTemp<u8>((int)size);
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &size)) {
        return false;
    }
    defer {
        DeleteProcThreadAttributeList(attrs);
    };
    HANDLE inherited = nullFile;
    if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &inherited, sizeof(inherited), nullptr,
                                   nullptr)) {
        return false;
    }
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = nullFile;
    startup.lpAttributeList = attrs;
    AutoCloseHandle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.IsValid() || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        return false;
    }
    str::Builder cmd;
    cmd.Append(QuoteCmdLineArgTemp(exe));
    for (Str arg : args) {
        cmd.AppendChar(' ');
        cmd.Append(QuoteCmdLineArgTemp(arg));
    }
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(CWStrTemp(exe), CWStrTemp(ToStr(cmd)), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED, nullptr,
                        CWStrTemp(path::GetDirTemp(exe)), &startup.StartupInfo, &process)) {
        return false;
    }
    AutoCloseHandle child(process.hProcess);
    AutoCloseHandle thread(process.hThread);
    if (!AssignProcessToJobObject(job, child) || ResumeThread(thread) == (DWORD)-1) {
        TerminateProcess(child, 1);
        return false;
    }
    while (OcrChildRunning(deadline, cancelled)) {
        if (WaitForSingleObject(child, kOcrPollMs) == WAIT_OBJECT_0) {
            DWORD status = 0;
            return GetExitCodeProcess(child, &status) && status == 0;
        }
    }
    TerminateJobObject(job, 1);
    WaitForSingleObject(child, INFINITE);
#else
    Vec<char*> argv;
    VecAppend(argv, CStrTemp(exe));
    for (Str arg : args) {
        VecAppend(argv, CStrTemp(arg));
    }
    VecAppend(argv, (char*)nullptr);
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions)) {
        return false;
    }
    defer {
        posix_spawn_file_actions_destroy(&actions);
    };
    if (posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) ||
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) ||
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO)) {
        return false;
    }
    posix_spawnattr_t attrs;
    if (posix_spawnattr_init(&attrs)) {
        return false;
    }
    defer {
        posix_spawnattr_destroy(&attrs);
    };
    pid_t pid;
    if (posix_spawnattr_setpgroup(&attrs, 0) || posix_spawnattr_setflags(&attrs, POSIX_SPAWN_SETPGROUP) ||
        posix_spawn(&pid, argv[0], &actions, &attrs, argv.els, environ)) {
        return false;
    }
    int status;
    while (OcrChildRunning(deadline, cancelled)) {
        pid_t waited = waitpid(pid, &status, WNOHANG);
        if (waited == pid) {
            return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }
        if (waited < 0 && errno != EINTR) {
            return false;
        }
        SleepInMs(kOcrPollMs);
    }
    kill(-pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
#endif
    return false;
}

// RapidOCR and PaddleOCR are found by reading Python's site-packages, not by
// running Python: endpoint protection like Sophos kills a PDF reader that
// starts an interpreter, so probing at startup kept the app from opening
// (#6680). Python only runs when OCR uses one of these engines.
// The checks match the earlier probe: a 3.x dist-info for the engine, plus
// importable engine and runtime packages, user site-packages included.

static StrVec OcrPythonCandidates(Str pathEnv) {
    StrVec dirs;
#if OS_WIN
    Split(&dirs, pathEnv, StrL(";"), true);
    const Str names[] = {StrL("python.exe"), StrL("python3.exe")};
#else
    Split(&dirs, pathEnv, StrL(":"), true);
    dirs.Append(StrL("/opt/homebrew/bin"));
    dirs.Append(StrL("/usr/local/bin"));
    dirs.Append(StrL("/usr/bin"));
    const Str names[] = {StrL("python3"), StrL("python")};
#endif
    StrVec candidates;
    for (Str dir : dirs) {
        if (!path::IsAbsolute(dir)) {
            continue;
        }
#if OS_WIN
        if (str::EqI(path::GetBaseNameTemp(dir), StrL("WindowsApps"))) {
            continue;
        }
#endif
        for (Str name : names) {
            auto exe = path::JoinTemp(dir, name);
#if OS_WIN
            bool usable = file::Exists(exe);
#else
            bool usable = file::Exists(exe) && access(CStrTemp(exe), X_OK) == 0;
#endif
            if (usable && candidates.Find(exe) < 0) {
                candidates.Append(exe);
            }
        }
    }
    return candidates;
}

// Value of `key = value` in pyvenv.cfg, empty if missing.
static TempStr PyVenvValueTemp(Str cfg, Str key) {
    StrVec lines;
    Split(&lines, cfg, StrL("\n"), true);
    for (Str line : lines) {
        int eq = str::IndexOfChar(line, '=');
        if (eq < 0) {
            continue;
        }
        Str name(line.s, eq);
        str::TrimWSInPlace(name, str::TrimOpt::Both);
        if (!str::EqI(name, key)) {
            continue;
        }
        Str value(line.s + eq + 1, len(line) - eq - 1);
        str::TrimWSInPlace(value, str::TrimOpt::Both);
        return str::DupTemp(value);
    }
    return {};
}

// "3.13.1" (pyvenv.cfg version) => "3.13"
static TempStr PyMajorMinorTemp(Str version) {
    StrVec parts;
    Split(&parts, version, StrL("."), true);
    if (len(parts) < 2 || !str::Eq(parts[0], StrL("3")) || ParseInt(parts[1]) <= 0) {
        return {};
    }
    return fmt("3.%d", ParseInt(parts[1]));
}

struct PyVenv {
    Str cfg;
    ~PyVenv() { str::Free(cfg); }
    bool Read(Str root) {
        cfg = file::ReadFile(path::JoinTemp(root, StrL("pyvenv.cfg")));
        return cfg.s != nullptr;
    }
    bool IncludesSystem() { return str::EqI(PyVenvValueTemp(cfg, StrL("include-system-site-packages")), StrL("true")); }
    TempStr HomeTemp() { return PyVenvValueTemp(cfg, StrL("home")); }
    TempStr VersionTemp() {
        TempStr v = PyMajorMinorTemp(PyVenvValueTemp(cfg, StrL("version")));
        return len(v) ? v : PyMajorMinorTemp(PyVenvValueTemp(cfg, StrL("version_info")));
    }
};

static void AppendUnique(StrVec& v, Str s) {
    if (len(s) && v.Find(s) < 0) {
        v.Append(s);
    }
}

#if OS_WIN
// "313" / "313t" for each python3XY.dll next to python.exe in an install dir
static void PythonDllVersions(Str dir, StrVec& versions) {
    for (int minor = 6; minor < 40; minor++) {
        for (Str suffix : {StrL(""), StrL("t")}) {
            if (file::Exists(path::JoinTemp(dir, fmt("python3%d%s.dll", minor, suffix)))) {
                AppendUnique(versions, fmt("3%d%s", minor, suffix));
            }
        }
    }
}

// userDir is %APPDATA%, the parent of Python's user site-packages
static void PythonSitePackages(Str exe, Str userDir, StrVec& sites) {
    TempStr dir = path::GetDirTemp(exe);
    StrVec versions;
    // a venv has python.exe in Scripts and pyvenv.cfg above it
    TempStr root = str::EqI(path::GetBaseNameTemp(dir), StrL("Scripts")) ? path::GetDirTemp(dir) : dir;
    PyVenv venv;
    if (venv.Read(root)) {
        AppendUnique(sites, path::JoinTemp(root, StrL("Lib"), StrL("site-packages")));
        TempStr home = venv.HomeTemp();
        if (len(home) && venv.IncludesSystem()) {
            AppendUnique(sites, path::JoinTemp(home, StrL("Lib"), StrL("site-packages")));
        }
        TempStr version = venv.VersionTemp();
        if (len(version)) {
            AppendUnique(versions, str::ReplaceTemp(version, StrL("."), StrL("")));
        } else if (len(home)) {
            PythonDllVersions(home, versions);
        }
    } else {
        AppendUnique(sites, path::JoinTemp(dir, StrL("Lib"), StrL("site-packages")));
        PythonDllVersions(dir, versions);
    }
    for (Str v : versions) {
        TempStr name = str::JoinTemp(StrL("Python"), v);
        AppendUnique(sites, path::JoinTemp(path::JoinTemp(userDir, StrL("Python"), name), StrL("site-packages")));
    }
}
#else
// "3.12" / "3.13t" for each lib/python3.X under an install prefix
static void PythonLibVersions(Str prefix, StrVec& versions) {
    for (int minor = 6; minor < 40; minor++) {
        for (Str suffix : {StrL(""), StrL("t")}) {
            TempStr v = fmt("3.%d%s", minor, suffix);
            if (dir::Exists(path::JoinTemp(prefix, StrL("lib"), str::JoinTemp(StrL("python"), v)))) {
                AppendUnique(versions, v);
            }
        }
    }
}

// userDir is $HOME
static void PythonSitePackages(Str exe, Str userDir, StrVec& sites) {
    StrVec prefixes;
    StrVec versions;
    TempStr prefix = path::GetDirTemp(path::GetDirTemp(exe));
    PyVenv venv;
    TempStr real = path::NormalizeTemp(exe);
    if (venv.Read(prefix)) {
        // bin/python links to the base interpreter, whose packages a venv
        // only sees when it includes system site-packages
        prefixes.Append(prefix);
        TempStr home = venv.HomeTemp();
        if (len(home) && venv.IncludesSystem()) {
            AppendUnique(prefixes, path::GetDirTemp(home));
        }
        AppendUnique(versions, venv.VersionTemp());
    } else {
        prefixes.Append(prefix);
        AppendUnique(prefixes, path::GetDirTemp(path::GetDirTemp(real)));
    }
    // /usr/bin/python3 -> python3.12 names the version
    TempStr realName = path::GetBaseNameTemp(real);
    if (len(versions) == 0 && str::StartsWith(realName, StrL("python3."))) {
        AppendUnique(versions, Str(realName.s + 6, len(realName) - 6));
    }
    if (len(versions) == 0) {
        for (Str p : prefixes) {
            PythonLibVersions(p, versions);
        }
    }
    for (Str p : prefixes) {
        for (Str v : versions) {
            TempStr lib = str::JoinTemp(StrL("python"), v);
            AppendUnique(sites, path::JoinTemp(path::JoinTemp(p, StrL("lib"), lib), StrL("site-packages")));
            // Debian and Ubuntu
            AppendUnique(sites, path::JoinTemp(path::JoinTemp(p, StrL("local/lib"), lib), StrL("dist-packages")));
        }
        AppendUnique(sites, path::JoinTemp(p, StrL("lib/python3"), StrL("dist-packages")));
    }
    for (Str v : versions) {
        TempStr lib = str::JoinTemp(StrL("python"), v);
        AppendUnique(sites, path::JoinTemp(path::JoinTemp(userDir, StrL(".local/lib"), lib), StrL("site-packages")));
        // macOS framework builds
        AppendUnique(sites, path::JoinTemp(path::JoinTemp(userDir, StrL("Library/Python"), v),
                                           StrL("lib/python/site-packages")));
    }
}
#endif

// What `import pkg` and `import runtime` would find, and a 3.x install of
// `dist` (pip's <dist>-<version>.dist-info), in any of the site-packages.
static bool HasOcrEngine(const StrVec& sites, Str dist, Str pkg, Str runtime) {
    bool hasPkg = false;
    bool hasRuntime = false;
    bool hasDist = false;
    TempStr distPrefix = str::JoinTemp(dist, StrL("-3."));
    for (Str site : sites) {
        hasRuntime = hasRuntime || dir::Exists(path::JoinTemp(site, runtime));
        if (!dir::Exists(path::JoinTemp(site, pkg))) {
            continue;
        }
        hasPkg = true;
        DirIter di(site);
        di.includeFiles = false;
        di.includeDirs = true;
        for (DirIterEntry* e : di) {
            if (str::StartsWithI(e->name, distPrefix) && str::EndsWithI(e->name, StrL(".dist-info"))) {
                hasDist = true;
                break;
            }
        }
    }
    return hasPkg && hasRuntime && hasDist;
}

void FindExternalOcrPythons(Str pathEnv, Str userDir, StrVec& found, AtomicInt* stop) {
    Str paths[2]{};
    StrVec candidates = OcrPythonCandidates(pathEnv);
    for (Str exe : candidates) {
        if (stop && AtomicIntGet(stop)) {
            break;
        }
        StrVec sites;
        PythonSitePackages(exe, userDir, sites);
        if (!len(paths[0]) && HasOcrEngine(sites, StrL("rapidocr"), StrL("rapidocr"), StrL("onnxruntime"))) {
            paths[0] = exe;
        }
        if (!len(paths[1]) && HasOcrEngine(sites, StrL("paddleocr"), StrL("paddleocr"), StrL("paddle"))) {
            paths[1] = exe;
        }
        if (len(paths[0]) && len(paths[1])) {
            break;
        }
    }
    for (Str python : paths) {
        found.Append(python);
    }
}

static void ProbeOcrPackages() {
#if OS_WIN
    Str userDir = GetEnvVariableTemp(StrL("APPDATA"));
#else
    Str userDir = GetEnvVariableTemp(StrL("HOME"));
#endif
    StrVec found;
    FindExternalOcrPythons(GetEnvVariableTemp(StrL("PATH")), userDir, found, &gStopOcrProbe);
    if (len(found[0]) || len(found[1])) {
        logf("External OCR: RapidOCR '%s', PaddleOCR '%s'\n", found[0], found[1]);
    }
    ScopedMutex lock(&gExternalOcrLock);
    for (Str python : found) {
        gExternalOcrPaths.Append(python);
    }
}

void DetectExternalOcr() {
    gOcrProbeThread = StartThread(MkFunc0Void(ProbeOcrPackages), StrL("DetectExternalOcr"));
}

void StopExternalOcrDetection() {
    if (gOcrProbeThread) {
        AtomicIntSet(&gStopOcrProbe, 1);
        JoinThread(&gOcrProbeThread, -1);
    }
}

struct ExternalOcrLanguage {
    Str code;
    Str paddle;
    Str name;
};

static constexpr ExternalOcrLanguage kExternalLanguages[] = {
    {StrL("eng"), StrL("en"), StrL("English")},
    {StrL("chi_sim"), StrL("ch"), StrL("Chinese (Simplified)")},
    {StrL("chi_tra"), StrL("chinese_cht"), StrL("Chinese (Traditional)")},
    {StrL("ara"), StrL("ar"), StrL("Arabic")},
    {StrL("nld"), StrL("nl"), StrL("Dutch")},
    {StrL("fra"), StrL("fr"), StrL("French")},
    {StrL("deu"), StrL("de"), StrL("German")},
    {StrL("hin"), StrL("hi"), StrL("Hindi")},
    {StrL("ita"), StrL("it"), StrL("Italian")},
    {StrL("jpn"), StrL("japan"), StrL("Japanese")},
    {StrL("kor"), StrL("korean"), StrL("Korean")},
    {StrL("pol"), StrL("pl"), StrL("Polish")},
    {StrL("por"), StrL("pt"), StrL("Portuguese")},
    {StrL("rus"), StrL("ru"), StrL("Russian")},
    {StrL("spa"), StrL("es"), StrL("Spanish")},
    {StrL("ukr"), StrL("uk"), StrL("Ukrainian")},
    {StrL("vie"), StrL("vi"), StrL("Vietnamese")},
};

static Str ExternalLang(OcrBackend backend, Str language) {
    if (backend == OcrBackend::RapidOcr) {
        if (str::EqI(language, StrL("eng")) || str::EqI(language, StrL("chi_sim")) ||
            str::EqI(language, StrL("eng+chi_sim")) || str::EqI(language, StrL("chi_sim+eng"))) {
            return StrL("ch");
        }
        return {};
    }
    for (auto& entry : kExternalLanguages) {
        if (str::EqI(language, entry.code) || str::EqI(language, entry.paddle)) {
            return entry.paddle;
        }
    }
    return {};
}

bool ExternalOcrSupports(OcrBackend backend, Str language) {
    return len(ExternalLang(backend, language)) > 0;
}

void ListExternalOcrLanguages(OcrBackend backend, StrVec& codes, StrVec& labels) {
    for (auto& entry : kExternalLanguages) {
        if (ExternalOcrSupports(backend, entry.code)) {
            codes.Append(entry.code);
            labels.Append(fmt("%s (%s)", entry.name, entry.code));
        }
    }
}

// Use the Python APIs to get text and geometry as data, independent of CLI output.
constexpr Str kOcrInference = StrL(R"PY(
import json
import math
import re
import site
import sys
import traceback

input_path, output_path, width, height, stride, backend, lang = sys.argv[1:]
def report_error(error_type, error, trace):
    with open(output_path, 'w', encoding='utf-8') as out:
        out.write(''.join(traceback.format_exception_only(error_type, error))[:1000])
    sys.__excepthook__(error_type, error, trace)

sys.excepthook = report_error
sys.path.append(site.getusersitepackages())
import numpy as np

width, height, stride = int(width), int(height), int(stride)
gray = np.fromfile(input_path, dtype=np.uint8).reshape((height, stride))[:, :width]
image = np.repeat(gray[:, :, None], 3, axis=2)
if backend == 'rapidocr':
    from rapidocr import RapidOCR
    result = RapidOCR()(image)
    lines = zip(result.txts, result.boxes) if result.txts is not None else ()
else:
    from paddleocr import PaddleOCR
    # Paddle 3.3's oneDNN path cannot run the default PP-OCRv6 detector on Windows.
    engine = PaddleOCR(lang=lang, device='cpu', enable_mkldnn=False, use_doc_orientation_classify=False,
                       use_doc_unwarping=False, use_textline_orientation=False)
    lines = [(text, box) for page in engine.predict(image)
             for text, box in zip(page['rec_texts'], page['rec_polys'])]

words = []
for text, box in lines:
    text = text.strip().replace('\x00', '')
    if not text:
        continue
    left = float(min(p[0] for p in box))
    right = float(max(p[0] for p in box))
    top = math.floor(min(p[1] for p in box))
    bottom = math.ceil(max(p[1] for p in box))
    if not any('\u0590' <= c <= '\u08ff' for c in text):
        for match in re.finditer(r'\S+', text):
            x0 = left + (right - left) * match.start() / len(text)
            x1 = left + (right - left) * match.end() / len(text)
            words.append([math.floor(x0), top, math.ceil(x1), bottom, match.group()])
    else:
        words.append([math.floor(left), top, math.ceil(right), bottom, text])
with open(output_path, 'w', encoding='utf-8') as out:
    json.dump(words, out, ensure_ascii=False)
)PY");

static bool ReadExternalOcr(Str data, const OcrImage& image, OcrResult& result) {
    if (!str::StartsWith(data, StrL("["))) {
        return false;
    }
    json::Reader reader(data);
    int coords[4]{};
    int col = 0;
    int row = 0;
    int prevTop = 0;
    for (const json::Value& value : reader) {
        auto* index = json::PathNth(value.path, 1);
        if (json::PathSegIndex(value.path) != row || json::PathSegIndex(index) != col || index->next) {
            return false;
        }
        if (col < dimofi(coords)) {
            if (value.type != json::Type::Number || len(value.value) > 8) {
                return false;
            }
            int limit = col % 2 == 0 ? image.width : image.height;
            coords[col++] = std::clamp(ParseInt(value.value), 0, limit);
            continue;
        }
        if (value.type != json::Type::String || !len(value.value)) {
            return false;
        }
        int dx = coords[2] - coords[0];
        int dy = coords[3] - coords[1];
        if (dx > 0 && dy > 0) {
            if (result.text.len) {
                result.text.AppendChar(abs(prevTop - coords[1]) > dy / 2 ? '\n' : ' ');
            }
            prevTop = coords[1];
            result.text.Append(value.value);
            result.words.Append(value.value);
            VecAppend(result.boxes, Rect{coords[0], coords[1], dx, dy});
        }
        col = 0;
        row++;
    }
    return reader.Ok() && col == 0;
}

struct ExternalOcr final : NativeOcr {
    Str python;
    OcrBackend backend;
    Str language;

    ExternalOcr(Str exe, OcrBackend backend, Str language)
        : python(str::Dup(exe)), backend(backend), language(language) {}

    ~ExternalOcr() override { str::Free(python); }
    int MaxSide() const override { return kExternalOcrMaxSide; }
    bool Recognize(const OcrImage&, OcrResult&, AtomicInt*) override;
};

bool ExternalOcr::Recognize(const OcrImage& image, OcrResult& result, AtomicInt* cancelled) {
    TempStr input = GetTempFilePathTemp(StrL("ocr-input-"));
    TempStr output = GetTempFilePathTemp(StrL("ocr-result-"));
    defer {
        if (len(input)) {
            file::Delete(input);
        }
        if (len(output)) {
            file::Delete(output);
        }
    };
    if (!len(input) || !len(output) ||
        !file::WriteFile(input, Str((const char*)image.pixels, image.height * image.stride))) {
        return false;
    }
    Str name = backend == OcrBackend::RapidOcr ? StrL("rapidocr") : StrL("paddleocr");
    const Str args[] = {StrL("-I"),
                        StrL("-B"),
                        StrL("-c"),
                        kOcrInference,
                        input,
                        output,
                        fmt("%d", image.width),
                        fmt("%d", image.height),
                        fmt("%d", image.stride),
                        name,
                        language};
    bool ok = RunOcrProcess(python, args, kExternalOcrMs, cancelled);
    auto size = file::GetSize(output);
    if (!ok) {
        if (size > 0 && size <= kExternalOcrMaxError && !(cancelled && AtomicIntGet(cancelled))) {
            Str error = file::ReadFile(output);
            logf("External OCR (%s): %s\n", name, error);
            str::Free(error);
        }
        return false;
    }
    if (size > kExternalOcrMaxOutput) {
        return false;
    }
    Str data = file::ReadFile(output);
    defer {
        str::Free(data);
    };
    return ReadExternalOcr(data, image, result);
}

NativeOcr* NewExternalOcr(OcrBackend backend, Str language) {
    auto exe = ExternalOcrPathTemp(backend);
    Str lang = ExternalLang(backend, language);
    if (!len(exe) || !len(lang)) {
        return nullptr;
    }
    return new ExternalOcr(exe, backend, lang);
}

#endif
