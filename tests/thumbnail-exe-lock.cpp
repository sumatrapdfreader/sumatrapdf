// Standalone COM host for thumbnail-exe-lock.ts. Never register the DLL.
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wrl/client.h>
#include <cstdio>

#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "uuid.lib")

using Microsoft::WRL::ComPtr;

#define CHECK_HR(expr)                                           \
    do {                                                         \
        HRESULT hr = (expr);                                     \
        if (FAILED(hr)) {                                        \
            fprintf(stderr, "%s failed (0x%08lx)\n", #expr, hr); \
            return hr;                                           \
        }                                                        \
    } while (0)

static HRESULT RenderThumbnail(HMODULE dll, const wchar_t* pdf) {
    auto getClass = reinterpret_cast<decltype(&DllGetClassObject)>(GetProcAddress(dll, "DllGetClassObject"));
    if (!getClass) {
        return E_NOINTERFACE;
    }
    CLSID clsid{};
    CHECK_HR(CLSIDFromString(L"{3D3B1846-CC43-42AE-BFF9-D914083C2BA3}", &clsid));
    ComPtr<IClassFactory> factory;
    CHECK_HR(getClass(clsid, IID_PPV_ARGS(&factory)));
    ComPtr<IInitializeWithStream> init;
    CHECK_HR(factory->CreateInstance(nullptr, IID_PPV_ARGS(&init)));
    ComPtr<IStream> stream;
    CHECK_HR(SHCreateStreamOnFileEx(pdf, STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &stream));
    CHECK_HR(init->Initialize(stream.Get(), STGM_READ));
    ComPtr<IThumbnailProvider> provider;
    CHECK_HR(init.As(&provider));

    HBITMAP image = nullptr;
    WTS_ALPHATYPE alpha{};
    CHECK_HR(provider->GetThumbnail(192, &image, &alpha));
    BITMAP bm{};
    bool rendered = image && GetObjectW(image, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0;
    DeleteObject(image);
    return rendered ? S_OK : E_FAIL;
}

// A rename to an unused name can succeed even when replacing the mapped EXE fails.
static bool ReplaceExe(const char* phase) {
    if (!CopyFileW(L"SumatraPDF.exe", L"stage.tmp", TRUE)) {
        fprintf(stderr, "%s: CopyFileW failed (%lu)\n", phase, GetLastError());
        return false;
    }
    if (!MoveFileExW(L"stage.tmp", L"SumatraPDF.exe", MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fprintf(stderr, "%s: MoveFileExW: SumatraPDF.exe (%lu)\n", phase, GetLastError());
        DeleteFileW(L"stage.tmp");
        return false;
    }
    return true;
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 2 || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        return 1;
    }
    HMODULE dll =
        LoadLibraryExW(L"PdfPreview.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll || !ReplaceExe("before rendering")) {
        fprintf(stderr, "Cannot load the preview DLL or replace the test copy\n");
        return 1;
    }
    // links.pdf needs a font from the EXE. The COM references die on return.
    if (FAILED(RenderThumbnail(dll, argv[1]))) {
        fprintf(stderr, "Failed to render the PDF thumbnail\n");
        return 1;
    }
    bool released = ReplaceExe("after rendering");
    auto canUnload = reinterpret_cast<decltype(&DllCanUnloadNow)>(GetProcAddress(dll, "DllCanUnloadNow"));
    if (!canUnload || canUnload() != S_OK || !FreeLibrary(dll) || GetModuleHandleW(L"PdfPreview.dll")) {
        fprintf(stderr, "Failed to unload PdfPreview.dll\n");
        return 1;
    }
    bool unloaded = ReplaceExe("after unloading PdfPreview.dll");
    CoUninitialize();
    return released && unloaded ? 0 : 1;
}
