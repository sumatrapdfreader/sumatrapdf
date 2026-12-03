/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"
#include "base/AutoWin.h"

#include <roapi.h>
#include <robuffer.h>
#include <windows.media.ocr.h>

#include "Ocr.h"

namespace wo = ABI::Windows::Media::Ocr;
namespace wg = ABI::Windows::Globalization;
namespace wi = ABI::Windows::Graphics::Imaging;
namespace ws = ABI::Windows::Storage::Streams;
namespace wf = ABI::Windows::Foundation;

struct OcrWinRt {
    decltype(&RoInitialize) init;
    decltype(&RoUninitialize) uninit;
    decltype(&RoGetActivationFactory) getFactory;
    decltype(&WindowsCreateString) makeString;
    decltype(&WindowsDeleteString) dropString;
    decltype(&WindowsGetStringRawBuffer) getString;

    template <typename T>
    HRESULT Factory(const wchar_t* name, T** factory) const {
        HSTRING id = nullptr;
        HRESULT hr = makeString(name, (UINT32)wcslen(name), &id);
        if (SUCCEEDED(hr)) {
            hr = getFactory(id, __uuidof(T), (void**)factory);
            dropString(id);
        }
        return hr;
    }

    TempStr TextTemp(HSTRING text) const {
        UINT32 length = 0;
        const wchar_t* chars = getString(text, &length);
        return ToUtf8Temp(WStr(chars, (int)length));
    }
};

static OcrWinRt LoadOcrWinRt() {
    auto module = GetModuleHandleW(L"combase.dll");
    if (!module) {
        return {};
    }
    OcrWinRt api{
        (decltype(OcrWinRt::init))GetProcAddress(module, "RoInitialize"),
        (decltype(OcrWinRt::uninit))GetProcAddress(module, "RoUninitialize"),
        (decltype(OcrWinRt::getFactory))GetProcAddress(module, "RoGetActivationFactory"),
        (decltype(OcrWinRt::makeString))GetProcAddress(module, "WindowsCreateString"),
        (decltype(OcrWinRt::dropString))GetProcAddress(module, "WindowsDeleteString"),
        (decltype(OcrWinRt::getString))GetProcAddress(module, "WindowsGetStringRawBuffer"),
    };
    if (!api.init || !api.uninit || !api.getFactory || !api.makeString || !api.dropString || !api.getString) {
        return {};
    }
    return api;
}

using WinOcrLanguages = ABI::Windows::Foundation::Collections::IVectorView<wg::Language*>;

void ListWindowsOcrLanguages(StrVec& codes, StrVec& labels) {
    auto api = LoadOcrWinRt();
    if (!api.init) {
        return;
    }
    HRESULT hr = api.init(RO_INIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        return;
    }
    defer {
        if (SUCCEEDED(hr)) {
            api.uninit();
        }
    };
    AutoReleaseComPtr<wo::IOcrEngineStatics> factory;
    AutoReleaseComPtr<WinOcrLanguages> languages;
    UINT32 count = 0;
    if (FAILED(api.Factory(RuntimeClass_Windows_Media_Ocr_OcrEngine, &factory)) ||
        FAILED(factory->get_AvailableRecognizerLanguages(&languages)) || !languages ||
        FAILED(languages->get_Size(&count))) {
        return;
    }
    for (UINT32 i = 0; i < count; i++) {
        AutoReleaseComPtr<wg::ILanguage> language;
        HSTRING tag = nullptr;
        if (FAILED(languages->GetAt(i, &language)) || !language || FAILED(language->get_LanguageTag(&tag))) {
            continue;
        }
        TempStr code = api.TextTemp(tag);
        api.dropString(tag);
        if (!len(code) || codes.FindI(code) >= 0) {
            continue;
        }
        HSTRING displayName = nullptr;
        TempStr name;
        if (SUCCEEDED(language->get_DisplayName(&displayName))) {
            name = api.TextTemp(displayName);
            api.dropString(displayName);
        }
        codes.Append(code);
        labels.Append(len(name) ? fmt("%s (%s)", name, code) : code);
    }
}

static bool MatchesOcrLanguage(Str requested, const wchar_t* tag) {
    if (str::EqI(requested, ToUtf8Temp(WStr(tag)))) {
        return true;
    }
    if (str::Contains(requested, StrL("-"))) {
        return false;
    }
    wchar_t iso[LOCALE_NAME_MAX_LENGTH];
    LCTYPE key = len(requested) == 2 ? LOCALE_SISO639LANGNAME : LOCALE_SISO639LANGNAME2;
    return GetLocaleInfoEx(tag, key, iso, dimofi(iso)) > 0 && str::EqI(requested, ToUtf8Temp(WStr(iso)));
}

static bool CreateWinEngine(const OcrWinRt& api, Str language, wo::IOcrEngine** engine, UINT32& maxSide) {
    AutoReleaseComPtr<wo::IOcrEngineStatics> factory;
    if (FAILED(api.Factory(RuntimeClass_Windows_Media_Ocr_OcrEngine, &factory)) ||
        FAILED(factory->get_MaxImageDimension(&maxSide)) || !maxSide) {
        return false;
    }
    AutoReleaseComPtr<WinOcrLanguages> languages;
    UINT32 count = 0;
    if (FAILED(factory->get_AvailableRecognizerLanguages(&languages)) || !languages ||
        FAILED(languages->get_Size(&count))) {
        return false;
    }
    for (UINT32 i = 0; i < count; i++) {
        AutoReleaseComPtr<wg::ILanguage> candidate;
        HSTRING tag = nullptr;
        if (FAILED(languages->GetAt(i, &candidate)) || !candidate || FAILED(candidate->get_LanguageTag(&tag))) {
            continue;
        }
        bool matches = MatchesOcrLanguage(language, api.getString(tag, nullptr));
        api.dropString(tag);
        if (matches && SUCCEEDED(factory->TryCreateFromLanguage(candidate, engine)) && *engine) {
            return true;
        }
    }
    return false;
}

bool WindowsOcrHasLanguage(Str language) {
    auto api = LoadOcrWinRt();
    if (!api.init) {
        return false;
    }
    HRESULT hr = api.init(RO_INIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        return false;
    }
    defer {
        if (SUCCEEDED(hr)) {
            api.uninit();
        }
    };
    AutoReleaseComPtr<wo::IOcrEngine> engine;
    UINT32 maxSide = 0;
    return CreateWinEngine(api, language, &engine, maxSide);
}

using WinOcrOperation = __FIAsyncOperation_1_Windows__CMedia__COcr__COcrResult;

struct WindowsOcr final : NativeOcr {
    OcrWinRt api;
    AutoReleaseComPtr<wo::IOcrEngine> engine;
    UINT32 maxSide = 0;

    explicit WindowsOcr(const OcrWinRt& api) : api(api) {}
    ~WindowsOcr() override {
        engine = nullptr;
        api.uninit();
    }

    int MaxSide() const override { return (int)maxSide; }
    bool Recognize(const OcrImage&, OcrResult&, AtomicInt*) override;
};

static bool MakeOcrBitmap(const OcrWinRt& api, const OcrImage& image, wi::ISoftwareBitmap** bitmap) {
    AutoReleaseComPtr<ws::IBufferFactory> buffers;
    AutoReleaseComPtr<wi::ISoftwareBitmapStatics> bitmaps;
    if (FAILED(api.Factory(RuntimeClass_Windows_Storage_Streams_Buffer, &buffers)) ||
        FAILED(api.Factory(RuntimeClass_Windows_Graphics_Imaging_SoftwareBitmap, &bitmaps))) {
        return false;
    }
    UINT32 size = (UINT32)image.width * image.height;
    AutoReleaseComPtr<ws::IBuffer> buffer;
    AutoReleaseComPtr<Windows::Storage::Streams::IBufferByteAccess> bytes;
    BYTE* dst = nullptr;
    if (FAILED(buffers->Create(size, &buffer)) || FAILED(buffer->QueryInterface(IID_PPV_ARGS(&bytes))) ||
        FAILED(bytes->Buffer(&dst)) || FAILED(buffer->put_Length(size))) {
        return false;
    }
    for (int y = 0; y < image.height; y++) {
        memcpy(dst + (size_t)y * image.width, image.pixels + (size_t)y * image.stride, image.width);
    }
    return SUCCEEDED(
        bitmaps->CreateCopyFromBuffer(buffer, wi::BitmapPixelFormat_Gray8, image.width, image.height, bitmap));
}

static bool ReadOcrLine(const OcrWinRt& api, wo::IOcrLine* line, OcrResult& result) {
    HSTRING text = nullptr;
    if (FAILED(line->get_Text(&text))) {
        return false;
    }
    if (len(ToStr(result.text))) {
        result.text.AppendChar('\n');
    }
    result.text.Append(api.TextTemp(text));
    api.dropString(text);
    AutoReleaseComPtr<ABI::Windows::Foundation::Collections::IVectorView<wo::OcrWord*>> words;
    UINT32 count = 0;
    if (FAILED(line->get_Words(&words)) || FAILED(words->get_Size(&count))) {
        return false;
    }
    for (UINT32 i = 0; i < count; i++) {
        AutoReleaseComPtr<wo::IOcrWord> word;
        wf::Rect bounds{};
        if (FAILED(words->GetAt(i, &word)) || FAILED(word->get_BoundingRect(&bounds)) ||
            FAILED(word->get_Text(&text))) {
            return false;
        }
        auto value = api.TextTemp(text);
        api.dropString(text);
        if (len(value) && bounds.Width > 0 && bounds.Height > 0) {
            result.words.Append(value);
            VecAppend(result.boxes,
                      Rect::FromXY((int)floorf(bounds.X), (int)floorf(bounds.Y), (int)ceilf(bounds.X + bounds.Width),
                                   (int)ceilf(bounds.Y + bounds.Height)));
        }
    }
    return true;
}

bool WindowsOcr::Recognize(const OcrImage& image, OcrResult& result, AtomicInt* cancelled) {
    AutoReleaseComPtr<wi::ISoftwareBitmap> bitmap;
    AutoReleaseComPtr<WinOcrOperation> operation;
    AutoReleaseComPtr<wf::IAsyncInfo> info;
    if (!MakeOcrBitmap(api, image, &bitmap) || FAILED(engine->RecognizeAsync(bitmap, &operation)) ||
        FAILED(operation->QueryInterface(IID_PPV_ARGS(&info)))) {
        return false;
    }
    wf::AsyncStatus status;
    while (SUCCEEDED(info->get_Status(&status)) && status == wf::AsyncStatus::Started) {
        if (cancelled && AtomicIntGet(cancelled)) {
            info->Cancel();
            return false;
        }
        SleepInMs(2);
    }
    AutoReleaseComPtr<wo::IOcrResult> output;
    AutoReleaseComPtr<ABI::Windows::Foundation::Collections::IVectorView<wo::OcrLine*>> lines;
    UINT32 count = 0;
    if (FAILED(operation->GetResults(&output)) || FAILED(output->get_Lines(&lines)) ||
        FAILED(lines->get_Size(&count))) {
        return false;
    }
    for (UINT32 i = 0; i < count; i++) {
        AutoReleaseComPtr<wo::IOcrLine> line;
        if (FAILED(lines->GetAt(i, &line)) || !ReadOcrLine(api, line, result)) {
            return false;
        }
    }
    return true;
}

NativeOcr* NewWindowsOcr(Str language) {
    auto api = LoadOcrWinRt();
    if (!api.init || FAILED(api.init(RO_INIT_MULTITHREADED))) {
        return nullptr;
    }
    auto* native = new WindowsOcr(api);
    if (!CreateWinEngine(api, language, &native->engine, native->maxSide)) {
        delete native;
        return nullptr;
    }
    return native;
}
