/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/CmdLineArgs.h"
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

constexpr int kOcrProbeMs = 2000;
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

// Probe the installed packages without importing the engines or loading models.
constexpr Str kOcrProbe = StrL(R"PY(
import importlib.metadata
import importlib.util
import site
import sys

sys.path.append(site.getusersitepackages())
def installed(package, runtime):
    try:
        return (int(importlib.metadata.version(package).split('.')[0]) == 3
                and importlib.util.find_spec(package) is not None
                and importlib.util.find_spec(runtime) is not None)
    except (ValueError, importlib.metadata.PackageNotFoundError):
        return False

with open(sys.argv[1], 'w', encoding='ascii') as out:
    out.write(('1' if installed('rapidocr', 'onnxruntime') else '0') +
              ('1' if installed('paddleocr', 'paddle') else '0'))
)PY");

static StrVec OcrPythonCandidates() {
    StrVec dirs;
#if OS_WIN
    Split(&dirs, GetEnvVariableTemp(StrL("PATH")), StrL(";"), true);
    const Str names[] = {StrL("python.exe"), StrL("python3.exe")};
#else
    Split(&dirs, GetEnvVariableTemp(StrL("PATH")), StrL(":"), true);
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

static void ProbeOcrPackages() {
    Str paths[2]{};
    StrVec candidates = OcrPythonCandidates();
    for (Str exe : candidates) {
        if (AtomicIntGet(&gStopOcrProbe)) {
            return;
        }
        TempStr output = GetTempFilePathTemp(StrL("ocr-detect-"));
        if (!len(output)) {
            break;
        }
        defer {
            file::Delete(output);
        };
        const Str args[] = {StrL("-I"), StrL("-B"), StrL("-c"), kOcrProbe, output};
        if (!RunOcrProcess(exe, args, kOcrProbeMs, &gStopOcrProbe) || file::GetSize(output) != 2) {
            continue;
        }
        Str found = file::ReadFile(output);
        defer {
            str::Free(found);
        };
        if (len(found) != 2) {
            continue;
        }
        for (int i = 0; i < dimofi(paths); i++) {
            if (!len(paths[i]) && found.s[i] == '1') {
                paths[i] = exe;
            }
        }
        if (len(paths[0]) && len(paths[1])) {
            break;
        }
    }
    ScopedMutex lock(&gExternalOcrLock);
    for (Str python : paths) {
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
