// Standalone COM host for epub-thumbnail-repeat.ts. Never register the DLL.
// Args: <PdfPreview.dll> <file.epub> <count>
#include <windows.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>

#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "uuid.lib")

using Microsoft::WRL::ComPtr;

// All COM references die on return, so the DLL shuts GDI+ down
static HRESULT RenderThumbnail(HMODULE dll, const wchar_t* epub) {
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
    HRESULT hr = CLSIDFromString(L"{80C4E4B1-2B0F-40D5-95AF-BE7B57FEA4F9}", &clsid);
    if (SUCCEEDED(hr)) hr = getClass(clsid, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateInstance(nullptr, IID_PPV_ARGS(&init));
    if (SUCCEEDED(hr)) hr = SHCreateStreamOnFileEx(epub, STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &stream);
    if (SUCCEEDED(hr)) hr = init->Initialize(stream.Get(), STGM_READ);
    if (SUCCEEDED(hr)) hr = init.As(&provider);
    if (SUCCEEDED(hr)) hr = provider->GetThumbnail(192, &image, &alpha);
    if (SUCCEEDED(hr) && !image) hr = E_FAIL;
    DeleteObject(image);
    return hr;
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 4 || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        return 1;
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    HMODULE dll = LoadLibraryExW(argv[1], nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!dll) {
        fprintf(stderr, "Cannot load the preview DLL (%lu)\n", GetLastError());
        return 1;
    }
    int count = _wtoi(argv[3]);
    DWORD gdiObjects = 0;
    for (int i = 0; i < count; i++) {
        HRESULT hr = RenderThumbnail(dll, argv[2]);
        if (FAILED(hr)) {
            fprintf(stderr, "Thumbnail %d failed (0x%08lx)\n", i + 1, hr);
            return 1;
        }
        DWORD n = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        if (i == 1) {
            gdiObjects = n;
        } else if (i > 1 && n > gdiObjects + 4) {
            fprintf(stderr, "GDI objects grew from %lu to %lu after %d thumbnails\n", gdiObjects, n, i + 1);
            return 1;
        }
    }
    return 0;
}
