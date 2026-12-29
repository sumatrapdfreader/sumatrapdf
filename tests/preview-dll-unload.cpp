// Standalone COM host for preview-dll-unload.ts. Never register the DLL.
// Args: <PdfPreview.dll> <clsid> <file> <count>
#include <windows.h>
#include <psapi.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>

#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "uuid.lib")

using Microsoft::WRL::ComPtr;

static HRESULT RenderThumbnail(HMODULE dll, const wchar_t* clsidStr, const wchar_t* path) {
    auto getClass = reinterpret_cast<decltype(&DllGetClassObject)>(GetProcAddress(dll, "DllGetClassObject"));
    if (!getClass) {
        return E_NOINTERFACE;
    }
    CLSID clsid{};
    ComPtr<IClassFactory> factory;
    ComPtr<IInitializeWithStream> init;
    ComPtr<IStream> stream;
    ComPtr<IThumbnailProvider> provider;
    HBITMAP image = nullptr;
    WTS_ALPHATYPE alpha{};
    HRESULT hr = CLSIDFromString(clsidStr, &clsid);
    if (SUCCEEDED(hr)) hr = getClass(clsid, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateInstance(nullptr, IID_PPV_ARGS(&init));
    if (SUCCEEDED(hr)) hr = SHCreateStreamOnFileEx(path, STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &stream);
    if (SUCCEEDED(hr)) hr = init->Initialize(stream.Get(), STGM_READ);
    if (SUCCEEDED(hr)) hr = init.As(&provider);
    if (SUCCEEDED(hr)) hr = provider->GetThumbnail(192, &image, &alpha);
    if (SUCCEEDED(hr) && !image) hr = E_FAIL;
    DeleteObject(image);
    return hr;
}

static SIZE_T PrivateKB() {
    PROCESS_MEMORY_COUNTERS_EX mem{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem));
    return mem.PrivateUsage / 1024;
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 5 || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        return 1;
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    int count = _wtoi(argv[4]);
    SIZE_T firstKB = 0;
    for (int i = 0; i < count; i++) {
        HMODULE dll = LoadLibraryExW(argv[1], nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!dll) {
            fprintf(stderr, "Cannot load the preview DLL (%lu)\n", GetLastError());
            return 1;
        }
        HRESULT hr = RenderThumbnail(dll, argv[2], argv[3]);
        if (FAILED(hr)) {
            fprintf(stderr, "Thumbnail %d failed (0x%08lx)\n", i + 1, hr);
            return 1;
        }
        auto canUnload = reinterpret_cast<decltype(&DllCanUnloadNow)>(GetProcAddress(dll, "DllCanUnloadNow"));
        if (!canUnload || canUnload() != S_OK) {
            fprintf(stderr, "The DLL does not want to unload after thumbnail %d\n", i + 1);
            return 1;
        }
        FreeLibrary(dll);
        // a thread of the DLL may keep it loaded until it is done
        for (int ms = 0; GetModuleHandleW(L"PdfPreview.dll"); ms += 10) {
            if (ms > 20000) {
                fprintf(stderr, "The DLL is still loaded after thumbnail %d\n", i + 1);
                return 1;
            }
            Sleep(10);
        }
        // unloading frees the DLL's caches. The first round also warms up Windows' own
        SIZE_T kb = PrivateKB();
        if (i == 0) {
            firstKB = kb;
        } else if (kb > firstKB + 5 * 1024) {
            fprintf(stderr, "Memory grew from %zu to %zu KB after %d thumbnails\n", firstKB, kb, i + 1);
            return 1;
        }
    }
    return 0;
}
