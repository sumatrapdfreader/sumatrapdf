/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

enum class OcrBackend {
    Auto,
    Tesseract,
    Windows,
    Mac,
    RapidOcr,
    PaddleOcr,
};

inline bool IsExternalOcr(OcrBackend backend) {
    return backend == OcrBackend::RapidOcr || backend == OcrBackend::PaddleOcr;
}

struct OcrImage {
    const u8* pixels;
    int width;
    int height;
    int stride;
};

struct OcrResult {
    str::Builder text;
    StrVec words;
    Vec<Rect> boxes;
};

struct NativeOcr {
    virtual ~NativeOcr() = default;
    virtual int MaxSide() const = 0;
    virtual bool Recognize(const OcrImage&, OcrResult&, AtomicInt* cancelled) = 0;
};

struct OcrEngine {
    NativeOcr* native = nullptr;
    Str language;
    Str dataDir;
    OcrBackend backend = OcrBackend::Tesseract;

    OcrEngine() = default;
    OcrEngine(const OcrEngine&) = delete;
    OcrEngine& operator=(const OcrEngine&) = delete;
    ~OcrEngine() { delete native; }

    int MaxSide() const { return native ? std::min(5000, native->MaxSide()) : 5000; }
};

#if !OS_WASM
void DetectExternalOcr();
void StopExternalOcrDetection();
// Pythons with RapidOCR and PaddleOCR installed, found without running them;
// userDir is %APPDATA% on Windows, $HOME elsewhere
void FindExternalOcrPythons(Str pathEnv, Str userDir, StrVec& found, AtomicInt* stop = nullptr);
TempStr ExternalOcrPathTemp(OcrBackend);
bool ExternalOcrSupports(OcrBackend, Str language);
void ListExternalOcrLanguages(OcrBackend, StrVec& codes, StrVec& labels);
NativeOcr* NewExternalOcr(OcrBackend, Str language);
#endif

#if OS_WIN
NativeOcr* NewWindowsOcr(Str language);
bool WindowsOcrHasLanguage(Str language);
void ListWindowsOcrLanguages(StrVec& codes, StrVec& labels);
#elif OS_DARWIN
NativeOcr* NewMacOcr(Str language);
void ListMacOcrLanguages(StrVec& codes, StrVec& labels);
#endif
