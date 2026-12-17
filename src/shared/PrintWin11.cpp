/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/GuessFileType.h"
#include "base/Pixmap.h"
#include "base/ScopedWin.h"
#include "base/UITask.h"
#include "base/Win.h"
#include "base/WinDynCalls.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "AppSettings.h"
#include "DisplayModel.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "SumatraDialogs.h"
#include "Translations.h"
#include "Print.h"

#include "SumatraLog.h"

// ng: `!__clang__` is ours. clang-cl rejects the Windows SDK's WinRT headers
// (`typedef struct Color Color;` in Windows.UI.h), so a -clang build gets the
// classic PrintDlgEx dialog only. The shipped build is MSVC.
#if OS_WIN && defined(_MSC_VER) && !defined(__clang__) && __has_include(<PrintManagerInterop.h>) && \
    __has_include(<DocumentSource.h>)

#pragma push_macro("NTDDI_VERSION")
#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN8
#include <d2d1_1.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <roapi.h>
#include <wincodec.h>
#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.graphics.printing.h>
#include <windows.graphics.printing.optiondetails.h>
#include <DocumentSource.h>
#include <DocumentTarget.h>
#include <PrintManagerInterop.h>
#include <PrintPreview.h>
#include <wrl.h>
#include <wrl/event.h>
#pragma pop_macro("NTDDI_VERSION")

#include "PrintWin11.h"

void PrintCurrentFileDeferred(MainWindow* win);

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::MakeAndInitialize;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using Microsoft::WRL::WinRtClassicComMix;

// the cap keeps the bitmap of a large page within reason
constexpr float kMaxRasterDpi = 300.f;

// grays out a previewed page that is not going to be printed
static const D2D1_COLOR_F kUnprintedPageVeil = {0.8f, 0.8f, 0.8f, 0.75f};

// peak bytes of a rendered band, matching the GDI print path. Bounds what the
// engine has to allocate for one render, whatever the page size and print DPI
constexpr i64 kMaxBandBytes = 16LL * 1024 * 1024;

namespace Printing = ABI::Windows::Graphics::Printing;
namespace Foundation = ABI::Windows::Foundation;

namespace OptDetails = ABI::Windows::Graphics::Printing::OptionDetails;

using PrintRequestedHandler =
    Foundation::ITypedEventHandler<Printing::PrintManager*, Printing::PrintTaskRequestedEventArgs*>;

// Windows 11 hosts the modern dialog in a separate, medium-integrity process.
// Once that handshake is known to fail (an elevated app, see issue #6156), stay
// on the classic dialog for the rest of the session.
static bool gWin11PrintUnavailable = false;

using OptionChangedHandler =
    Foundation::ITypedEventHandler<OptDetails::PrintTaskOptionDetails*, OptDetails::PrintTaskOptionChangedEventArgs*>;

// ids of the options we add to the dialog's "More settings" pane. They are ours,
// so they only have to be unique within the print task
static const WCHAR* kOptCenterHorizontally = L"sumatraCenterHorizontally";
static const WCHAR* kOptExtraRotation = L"sumatraExtraRotation";
static const WCHAR* kOptPageScaling = L"sumatraPageScaling";
static const WCHAR* kOptAutoRotate = L"sumatraAutoRotate";
static const WCHAR* kOptPageAlign = L"sumatraPageAlign";

// the page position option's items, in the order of PrintAlignAdv
static const WCHAR* kAlignItems[] = {L"center", L"top", L"topleft"};
static const char* kAlignLabels[] = {"Center", "Top center", "Top left"}; // Tr() keys, shared with the Advanced tab

// item ids of the rotation option, which is also how its value comes back
static const WCHAR* kRotationItems[] = {L"0", L"90", L"180", L"270"};

// the page scaling option's items, in the Advanced tab's order
struct ScaleItem {
    const WCHAR* id;
    PrintScaleAdv scale;
    const char* label; // Tr() key, shared with the Advanced tab
};
static const ScaleItem kScaleItems[] = {
    {L"shrink", PrintScaleAdv::Shrink, "&Shrink pages to printable area"},
    {L"fit", PrintScaleAdv::Fit, "&Fit pages to printable area"},
    {L"stretch", PrintScaleAdv::Stretch, "S&tretch pages to fill paper"},
    {L"none", PrintScaleAdv::None, "A&ctual size (1:1)"},
};

// The printer options the dialog offers, in the order it shows them. Unlike the
// classic PrintDlgEx dialog, this one has no button that opens the driver's own
// property sheet, so an option missing from this list can't be reached at all
// (discussion #6202). Listing them all is safe: Windows leaves out the ones the
// selected printer doesn't support.
using StdOptionGetter = HRESULT (STDMETHODCALLTYPE Printing::IStandardPrintTaskOptionsStatic::*)(HSTRING*);
static const StdOptionGetter kStdOptions[] = {
    &Printing::IStandardPrintTaskOptionsStatic::get_Copies,
    &Printing::IStandardPrintTaskOptionsStatic::get_Orientation,
    &Printing::IStandardPrintTaskOptionsStatic::get_ColorMode,
    &Printing::IStandardPrintTaskOptionsStatic::get_Duplex,
    &Printing::IStandardPrintTaskOptionsStatic::get_Collation,
    &Printing::IStandardPrintTaskOptionsStatic::get_MediaSize,
    &Printing::IStandardPrintTaskOptionsStatic::get_MediaType,
    &Printing::IStandardPrintTaskOptionsStatic::get_PrintQuality,
    &Printing::IStandardPrintTaskOptionsStatic::get_NUp,
    &Printing::IStandardPrintTaskOptionsStatic::get_InputBin,
    &Printing::IStandardPrintTaskOptionsStatic::get_Binding,
    &Printing::IStandardPrintTaskOptionsStatic::get_Staple,
    &Printing::IStandardPrintTaskOptionsStatic::get_HolePunch,
};

struct WinRtApi {
    decltype(&RoInitialize) roInitialize = nullptr;
    decltype(&RoGetActivationFactory) roGetActivationFactory = nullptr;
    decltype(&WindowsCreateString) windowsCreateString = nullptr;
    decltype(&WindowsDeleteString) windowsDeleteString = nullptr;
    decltype(&WindowsGetStringRawBuffer) windowsGetStringRawBuffer = nullptr;

    bool Load() {
        // combase is already in the process and is never unloaded, so prefer the
        // handle we can take without adding a reference on every print
        HMODULE combase = GetModuleHandleW(L"combase.dll");
        if (!combase) {
            combase = SafeLoadLibrary(StrL("combase.dll"));
        }
        if (!combase) {
            return false;
        }
        roInitialize = (decltype(roInitialize))GetProcAddress(combase, "RoInitialize");
        roGetActivationFactory = (decltype(roGetActivationFactory))GetProcAddress(combase, "RoGetActivationFactory");
        windowsCreateString = (decltype(windowsCreateString))GetProcAddress(combase, "WindowsCreateString");
        windowsDeleteString = (decltype(windowsDeleteString))GetProcAddress(combase, "WindowsDeleteString");
        windowsGetStringRawBuffer =
            (decltype(windowsGetStringRawBuffer))GetProcAddress(combase, "WindowsGetStringRawBuffer");
        return roInitialize && roGetActivationFactory && windowsCreateString && windowsDeleteString &&
               windowsGetStringRawBuffer;
    }
};

// loaded and initialized once, by EnsureWinRt()
static WinRtApi gWinRt;

// an HSTRING that frees itself; the WinRT calls below need a lot of them
struct ScopedHStr {
    HSTRING h = nullptr;

    ScopedHStr() = default;
    explicit ScopedHStr(const WCHAR* s) {
        if (s) {
            gWinRt.windowsCreateString(s, (UINT32)wcslen(s), &h);
        }
    }
    ScopedHStr(const ScopedHStr&) = delete;
    ScopedHStr& operator=(const ScopedHStr&) = delete;

    ~ScopedHStr() {
        if (h) {
            gWinRt.windowsDeleteString(h);
        }
    }
};

template <typename T>
static HRESULT GetActivationFactory(const WCHAR* runtimeClass, ComPtr<T>& factory) {
    ScopedHStr cls(runtimeClass);
    if (!cls.h) {
        return E_OUTOFMEMORY;
    }
    return gWinRt.roGetActivationFactory(cls.h, IID_PPV_ARGS(&factory));
}

// the option details hang off the print task's options, so both the dialog side
// (creating the options) and the render side (reading them) start here
static HRESULT GetOptionDetails(Printing::IPrintTaskOptionsCore* options,
                                ComPtr<OptDetails::IPrintTaskOptionDetails>& details) {
    ComPtr<OptDetails::IPrintTaskOptionDetailsStatic> statics;
    HRESULT hr =
        GetActivationFactory(RuntimeClass_Windows_Graphics_Printing_OptionDetails_PrintTaskOptionDetails, statics);
    if (FAILED(hr)) {
        return hr;
    }
    return statics->GetFromPrintTaskOptions(options, &details);
}

static HRESULT GetOptionValue(OptDetails::IPrintTaskOptionDetails* details, const WCHAR* optionId,
                              ComPtr<IInspectable>& value) {
    ComPtr<__FIMapView_2_HSTRING_Windows__CGraphics__CPrinting__COptionDetails__CIPrintOptionDetails> options;
    HRESULT hr = details->get_Options(&options);
    if (FAILED(hr)) {
        return hr;
    }
    ScopedHStr key(optionId);
    ComPtr<OptDetails::IPrintOptionDetails> option;
    hr = options->Lookup(key.h, &option);
    if (FAILED(hr)) {
        return hr;
    }
    return option->get_Value(&value);
}

static void SetOptionValue(OptDetails::IPrintOptionDetails* option, IInspectable* value) {
    boolean ok = false;
    option->TrySetValue(value, &ok);
}

static void SetOptionBool(OptDetails::IPrintOptionDetails* option, bool value) {
    ComPtr<Foundation::IPropertyValueStatics> statics;
    if (FAILED(GetActivationFactory(RuntimeClass_Windows_Foundation_PropertyValue, statics))) {
        return;
    }
    ComPtr<IInspectable> boxed;
    if (SUCCEEDED(statics->CreateBoolean((boolean)value, &boxed))) {
        SetOptionValue(option, boxed.Get());
    }
}

static void SetOptionStr(OptDetails::IPrintOptionDetails* option, const WCHAR* value) {
    ComPtr<Foundation::IPropertyValueStatics> statics;
    if (FAILED(GetActivationFactory(RuntimeClass_Windows_Foundation_PropertyValue, statics))) {
        return;
    }
    ScopedHStr str(value);
    ComPtr<IInspectable> boxed;
    if (SUCCEEDED(statics->CreateString(str.h, &boxed))) {
        SetOptionValue(option, boxed.Get());
    }
}

static bool UnboxBool(IInspectable* value, bool defVal) {
    ComPtr<Foundation::IPropertyValue> prop;
    if (!value || FAILED(value->QueryInterface(IID_PPV_ARGS(&prop)))) {
        return defVal;
    }
    boolean res = 0;
    if (FAILED(prop->GetBoolean(&res))) {
        return defVal;
    }
    return res != 0;
}

// an item list option's value is the id of the picked item; returns its index
// in ids, or defIdx when the value isn't one of them
static int UnboxItemIndex(IInspectable* value, const WCHAR* const* ids, int nIds, int defIdx) {
    ComPtr<Foundation::IPropertyValue> prop;
    if (!value || FAILED(value->QueryInterface(IID_PPV_ARGS(&prop)))) {
        return defIdx;
    }
    HSTRING hstr = nullptr;
    if (FAILED(prop->GetString(&hstr)) || !hstr) {
        return defIdx;
    }
    const WCHAR* str = gWinRt.windowsGetStringRawBuffer(hstr, nullptr);
    int res = defIdx;
    for (int i = 0; str && i < nIds; i++) {
        if (wstr::Eq(str, ids[i])) {
            res = i;
            break;
        }
    }
    gWinRt.windowsDeleteString(hstr);
    return res;
}

// the rotation option's value is the item id, i.e. "0", "90", "180" or "270"
static int UnboxRotation(IInspectable* value, int defVal) {
    int idx = UnboxItemIndex(value, kRotationItems, dimofi(kRotationItems), -1);
    return idx < 0 ? defVal : idx * 90;
}

static int ScaleItemIndex(PrintScaleAdv scale) {
    for (int i = 0; i < dimofi(kScaleItems); i++) {
        if (kScaleItems[i].scale == scale) {
            return i;
        }
    }
    return 0;
}

static PrintScaleAdv UnboxScale(IInspectable* value, PrintScaleAdv defVal) {
    const WCHAR* ids[dimofi(kScaleItems)];
    for (int i = 0; i < dimofi(kScaleItems); i++) {
        ids[i] = kScaleItems[i].id;
    }
    int idx = UnboxItemIndex(value, ids, dimofi(kScaleItems), -1);
    return idx < 0 ? defVal : kScaleItems[idx].scale;
}

// the Advanced page's labels carry an accelerator marker the print dialog has
// no use for
static TempWStr OptionLabelTemp(Str label) {
    TempStr noAccel = str::DupTemp(label);
    str::RemoveCharsInPlace(noAccel, StrL("&"));
    return ToWStrTemp(Str(noAccel.s));
}

class D2DFactoryLock {
    ID2D1Multithread* multithread = nullptr;

  public:
    explicit D2DFactoryLock(ID2D1Multithread* multithread) : multithread(multithread) {
        if (multithread) {
            multithread->Enter();
        }
    }

    ~D2DFactoryLock() {
        if (multithread) {
            multithread->Leave();
        }
    }
};

class PrintGraphics {
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1Multithread> d2dMultithread;
    ComPtr<ID3D11Device> d3dDevice;
    ComPtr<ID2D1Device> d2dDevice;
    ComPtr<IWICImagingFactory> wicFactory;

  public:
    HRESULT Initialize() {
        if (d2dDevice) {
            return S_OK;
        }

        HMODULE d2dModule = SafeLoadLibrary(StrL("d2d1.dll"));
        HMODULE d3dModule = SafeLoadLibrary(StrL("d3d11.dll"));
        if (!d2dModule || !d3dModule) {
            return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
        }
        using D2D1CreateFactoryFn = HRESULT(WINAPI*)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
        auto d2dCreateFactory = (D2D1CreateFactoryFn)GetProcAddress(d2dModule, "D2D1CreateFactory");
        auto d3dCreateDevice = (decltype(&D3D11CreateDevice))GetProcAddress(d3dModule, "D3D11CreateDevice");
        if (!d2dCreateFactory || !d3dCreateDevice) {
            return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        }

        D2D1_FACTORY_OPTIONS factoryOptions{};
        HRESULT hr = d2dCreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory1), &factoryOptions,
                                      (void**)d2dFactory.GetAddressOf());
        if (FAILED(hr)) {
            return hr;
        }
        hr = d2dFactory.As(&d2dMultithread);
        if (FAILED(hr)) {
            return hr;
        }

        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        hr = d3dCreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION,
                             &d3dDevice, nullptr, nullptr);
        if (FAILED(hr)) {
            hr = d3dCreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION,
                                 &d3dDevice, nullptr, nullptr);
        }
        if (FAILED(hr)) {
            return hr;
        }

        ComPtr<IDXGIDevice> dxgiDevice;
        hr = d3dDevice.As(&dxgiDevice);
        if (SUCCEEDED(hr)) {
            hr = d2dFactory->CreateDevice(dxgiDevice.Get(), &d2dDevice);
        }
        if (SUCCEEDED(hr)) {
            hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory));
        }
        return hr;
    }

    HRESULT CreatePreviewSurface(float width, float height, float dpi, ID3D11Texture2D** texture,
                                 IDXGISurface** surface, ID2D1DeviceContext** context) {
        if (!texture || !surface || !context || width <= 0 || height <= 0) {
            return E_INVALIDARG;
        }
        *texture = nullptr;
        *surface = nullptr;
        *context = nullptr;

        HRESULT hr = Initialize();
        if (FAILED(hr)) {
            return hr;
        }

        D2DFactoryLock factoryLock(d2dMultithread.Get());
        D3D11_TEXTURE2D_DESC textureDesc{};
        textureDesc.Width = (UINT)ceilf(width * dpi / 96.f);
        textureDesc.Height = (UINT)ceilf(height * dpi / 96.f);
        textureDesc.MipLevels = 1;
        textureDesc.ArraySize = 1;
        textureDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        textureDesc.SampleDesc.Count = 1;
        textureDesc.Usage = D3D11_USAGE_DEFAULT;
        textureDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

        ComPtr<ID3D11Texture2D> localTexture;
        hr = d3dDevice->CreateTexture2D(&textureDesc, nullptr, &localTexture);
        ComPtr<IDXGISurface> localSurface;
        if (SUCCEEDED(hr)) {
            hr = localTexture.As(&localSurface);
        }
        ComPtr<ID2D1DeviceContext> localContext;
        if (SUCCEEDED(hr)) {
            hr = d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &localContext);
        }

        D2D1_BITMAP_PROPERTIES1 bitmapProperties{};
        bitmapProperties.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE);
        bitmapProperties.dpiX = dpi;
        bitmapProperties.dpiY = dpi;
        bitmapProperties.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
        ComPtr<ID2D1Bitmap1> targetBitmap;
        if (SUCCEEDED(hr)) {
            hr = localContext->CreateBitmapFromDxgiSurface(localSurface.Get(), &bitmapProperties, &targetBitmap);
        }
        if (SUCCEEDED(hr)) {
            localContext->SetTarget(targetBitmap.Get());
            localContext->SetDpi(dpi, dpi);
            *texture = localTexture.Detach();
            *surface = localSurface.Detach();
            *context = localContext.Detach();
        }
        return hr;
    }

    HRESULT CreatePrintControl(IPrintDocumentPackageTarget* packageTarget, float rasterDpi,
                               ID2D1PrintControl** printControl) {
        if (!packageTarget || !printControl) {
            return E_INVALIDARG;
        }
        *printControl = nullptr;
        HRESULT hr = Initialize();
        if (FAILED(hr)) {
            return hr;
        }
        D2D1_PRINT_CONTROL_PROPERTIES properties{};
        properties.rasterDPI = rasterDpi;
        properties.colorSpace = D2D1_COLOR_SPACE_SRGB;
        properties.fontSubset = D2D1_PRINT_FONT_SUBSET_MODE_DEFAULT;
        return d2dDevice->CreatePrintControl(wicFactory.Get(), packageTarget, &properties, printControl);
    }

    HRESULT CreateDeviceContext(ID2D1DeviceContext** context) {
        if (!context) {
            return E_INVALIDARG;
        }
        *context = nullptr;
        HRESULT hr = Initialize();
        if (FAILED(hr)) {
            return hr;
        }
        return d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context);
    }
};

class PrintDocumentSource final
    : public RuntimeClass<RuntimeClassFlags<WinRtClassicComMix>, Printing::IPrintDocumentSource,
                          IPrintDocumentPageSource, IPrintPreviewPageCollection> {
  public:
    HRESULT STDMETHODCALLTYPE GetRuntimeClassName(HSTRING* runtimeName) override {
        if (!runtimeName) {
            return E_POINTER;
        }
        *runtimeName = nullptr;
        if (!gWinRt.windowsCreateString) {
            return E_NOTIMPL;
        }
        const WCHAR* name = L"Windows.Graphics.Printing.IPrintDocumentSource";
        return gWinRt.windowsCreateString(name, (UINT32)wcslen(name), runtimeName);
    }

    HRESULT STDMETHODCALLTYPE GetTrustLevel(TrustLevel* trustLevel) override {
        if (!trustLevel) {
            return E_POINTER;
        }
        *trustLevel = BaseTrust;
        return S_OK;
    }

  private:
    EngineBase* engine = nullptr;
    // the page the preview shows, at first the one the user is looking at
    int previewPage = 1;
    Print_Advanced_Data advanced;
    // CmdToggleMirror: print as shown
    bool mirror = false;
    float previewDpi = 96.f;
    Mutex mutex;
    // the pages to print, in the order of the job. The preview shows the whole
    // document under its own page numbers instead: the dialog reports "Current
    // page" as the number of the page its preview shows, which only means the
    // same page to both of us if the preview is never renumbered (#6609)
    Vec<int> pages;
    ComPtr<Printing::IPrintTaskOptionsCore> previewOptions;
    ComPtr<IPrintPreviewDxgiPackageTarget> previewTarget;
    PrintGraphics graphics;

    int FirstPage() const { return len(pages) > 0 ? pages[0] : 0; }

    int DocumentPage(UINT32 jobPage) const {
        if (jobPage < 1 || jobPage > (UINT32)len(pages)) {
            return 0;
        }
        return pages[(int)jobPage - 1];
    }

    // the preview asks for JOB_PAGE_APPLICATION_DEFINED after every pagination
    // to let us pick the page it shows: the one it showed before if that prints,
    // else the first one that does
    int PreviewStartPage() const {
        if (VecFind(pages, previewPage) >= 0) {
            return previewPage;
        }
        return FirstPage();
    }

    void UseAllPages() {
        EnsureFullLayout(engine);
        VecClear(pages);
        for (int pageNo = 1; pageNo <= engine->PageCount(); pageNo++) {
            VecAppend(pages, pageNo);
        }
    }

    // what the user picked in the dialog's "More settings" pane; the rest of
    // Print_Advanced_Data has no equivalent there and keeps its default
    void ReadAdvancedOptions(IInspectable* options) {
        ComPtr<Printing::IPrintTaskOptionsCore> core;
        if (FAILED(options->QueryInterface(IID_PPV_ARGS(&core)))) {
            return;
        }
        ComPtr<OptDetails::IPrintTaskOptionDetails> details;
        if (FAILED(GetOptionDetails(core.Get(), details))) {
            return;
        }
        ComPtr<IInspectable> value;
        if (SUCCEEDED(GetOptionValue(details.Get(), kOptCenterHorizontally, value))) {
            advanced.centerHorizontally = UnboxBool(value.Get(), advanced.centerHorizontally);
        }
        value.Reset();
        if (SUCCEEDED(GetOptionValue(details.Get(), kOptExtraRotation, value))) {
            advanced.extraRotation = UnboxRotation(value.Get(), advanced.extraRotation);
        }
        value.Reset();
        if (SUCCEEDED(GetOptionValue(details.Get(), kOptPageScaling, value))) {
            advanced.scale = UnboxScale(value.Get(), advanced.scale);
        }
        value.Reset();
        if (SUCCEEDED(GetOptionValue(details.Get(), kOptAutoRotate, value))) {
            advanced.autoRotate = UnboxBool(value.Get(), advanced.autoRotate);
        }
        value.Reset();
        if (SUCCEEDED(GetOptionValue(details.Get(), kOptPageAlign, value))) {
            int idx = UnboxItemIndex(value.Get(), kAlignItems, dimofi(kAlignItems), (int)advanced.align);
            advanced.align = (PrintAlignAdv)idx;
        }
    }

    void ReadPageRanges(IInspectable* options) {
        EnsureFullLayout(engine);
        VecClear(pages);
        ComPtr<Printing::IPrintTaskOptions2> options2;
        HRESULT hr = options->QueryInterface(IID_PPV_ARGS(&options2));
        ComPtr<__FIVector_1_Windows__CGraphics__CPrinting__CPrintPageRange> ranges;
        if (SUCCEEDED(hr)) {
            hr = options2->get_CustomPageRanges(&ranges);
        }
        UINT32 count = 0;
        if (SUCCEEDED(hr)) {
            hr = ranges->get_Size(&count);
        }
        if (FAILED(hr) || count == 0) {
            UseAllPages();
            return;
        }
        for (UINT32 i = 0; i < count; i++) {
            ComPtr<Printing::IPrintPageRange> range;
            if (FAILED(ranges->GetAt(i, range.GetAddressOf()))) {
                continue;
            }
            INT32 first = 0;
            INT32 last = 0;
            if (FAILED(range->get_FirstPageNumber(&first)) || FAILED(range->get_LastPageNumber(&last))) {
                continue;
            }
            first = std::max(1, first);
            last = std::min(engine->PageCount(), last);
            for (int pageNo = first; pageNo <= last; pageNo++) {
                VecAppend(pages, pageNo);
            }
        }
        if (len(pages) == 0) {
            UseAllPages();
        }
    }

    // Rasterizes pageNo into a bitmap of the laid-out page. The page is rendered
    // in horizontal device-pixel bands and copied into the bitmap band by band,
    // so the engine never allocates a whole page at print DPI -- the GDI path
    // bands for the same reason (see PrintPageInBands())
    HRESULT RenderPageBitmap(ID2D1DeviceContext* context, int pageNo, const PrintPageLayout& layout, float renderDpi,
                             ID2D1Bitmap1** bitmapOut, Size& sizeOut) {
        *bitmapOut = nullptr;
        RectF mediabox = engine->PageMediabox(pageNo);
        RectF devFull = engine->Transform(mediabox, pageNo, layout.zoom, layout.rotation);
        int fullW = (int)lroundf(devFull.dx);
        int fullH = (int)lroundf(devFull.dy);
        if (fullW <= 0 || fullH <= 0) {
            return E_FAIL;
        }

        D2D1_BITMAP_PROPERTIES1 bitmapProperties{};
        bitmapProperties.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE);
        bitmapProperties.dpiX = renderDpi;
        bitmapProperties.dpiY = renderDpi;
        ComPtr<ID2D1Bitmap1> bitmap;
        HRESULT hr =
            context->CreateBitmap(D2D1::SizeU((UINT32)fullW, (UINT32)fullH), nullptr, 0, bitmapProperties, &bitmap);
        if (FAILED(hr)) {
            return hr;
        }

        int bandH = (int)std::max((i64)1, kMaxBandBytes / ((i64)fullW * 4));
        bandH = std::min(bandH, fullH);
        int dy = 0;
        while (dy < fullH) {
            int h = std::min(bandH, fullH - dy);
            // the page-space rectangle that renders to exactly these device rows;
            // the inverse transform takes care of rotation
            RectF devBand(devFull.x, devFull.y + (float)dy, devFull.dx, (float)h);
            RectF pageBand = engine->Transform(devBand, pageNo, layout.zoom, layout.rotation, /* inverse */ true);
            RenderPageArgs args(pageNo, layout.zoom, layout.rotation, &pageBand, RenderTarget::Print);
            Pixmap* band = PixmapToBgra(engine->RenderPage(args));
            if (!band || !band->data) {
                FreePixmap(band);
                // couldn't allocate even a band: try thinner ones before giving
                // up, so the page still prints at full resolution
                if (bandH > 1) {
                    bandH = std::max(1, bandH / 2);
                    continue; // retry the same rows with a thinner band
                }
                return E_FAIL;
            }
            // CmdToggleMirror: a band is the page's full width, so flipping it mirrors the page
            if (mirror) {
                FlipPixmapHorizontally(band);
            }
            // the engine can be a pixel off on either axis; copy what both agree on
            UINT32 w = (UINT32)std::min(band->width, fullW);
            UINT32 rows = (UINT32)std::min(band->height, fullH - dy);
            D2D1_RECT_U dst = D2D1::RectU(0, (UINT32)dy, w, (UINT32)dy + rows);
            hr = bitmap->CopyFromMemory(&dst, band->data, (UINT32)band->stride);
            FreePixmap(band);
            if (FAILED(hr)) {
                return hr;
            }
            dy += h;
        }
        sizeOut = Size(fullW, fullH);
        *bitmapOut = bitmap.Detach();
        return S_OK;
    }

    HRESULT DrawPage(ID2D1DeviceContext* context, int pageNo, const Printing::PrintPageDescription& description,
                     float renderDpi) {
        float unitsPerDip = renderDpi / 96.f;
        Size paperSize((int)ceilf(description.PageSize.Width * unitsPerDip),
                       (int)ceilf(description.PageSize.Height * unitsPerDip));
        Rect printable((int)lroundf(description.ImageableRect.X * unitsPerDip),
                       (int)lroundf(description.ImageableRect.Y * unitsPerDip),
                       (int)lroundf(description.ImageableRect.Width * unitsPerDip),
                       (int)lroundf(description.ImageableRect.Height * unitsPerDip));
        PrintPageLayout layout =
            CalculatePrintPageLayout(*engine, pageNo, advanced, paperSize, printable, renderDpi, renderDpi,
                                     paperSize.dx < paperSize.dy, StrL("Windows print dialog"));

        ComPtr<ID2D1Bitmap1> bitmap;
        Size pageSize;
        HRESULT hr = RenderPageBitmap(context, pageNo, layout, renderDpi, &bitmap, pageSize);
        if (FAILED(hr)) {
            return hr;
        }

        Rect target;
        if (layout.isStretch) {
            target = Rect(printable.x, printable.y, printable.dx, printable.dy);
        } else {
            target = Rect(printable.x + layout.offset.x, printable.y + layout.offset.y, pageSize.dx, pageSize.dy);
        }
        D2D1_RECT_F destination = D2D1::RectF((float)target.x / unitsPerDip, (float)target.y / unitsPerDip,
                                              (float)target.BR().x / unitsPerDip, (float)target.BR().y / unitsPerDip);
        context->DrawBitmap(bitmap.Get(), destination, 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr,
                            nullptr);
        return S_OK;
    }

  public:
    HRESULT RuntimeClassInitialize(EngineBase* sourceEngine, int currentPage, PrintScaleAdv scale, float previewDpi,
                                   bool mirrorPages) {
        if (!sourceEngine) {
            return E_INVALIDARG;
        }
        engine = sourceEngine;
        engine->AddRef();
        previewPage = currentPage;
        advanced = Print_Advanced_Data(PrintRangeAdv::All, scale);
        SetPrintAdvancedDefaults(&advanced);
        mirror = mirrorPages;
        this->previewDpi = previewDpi;
        UseAllPages();
        return S_OK;
    }

    ~PrintDocumentSource() override { SafeEngineRelease(&engine); }

    // a custom option changed: nothing re-paginates on its own, so ask for the
    // preview to be built again with the new value
    void InvalidatePreview() {
        ScopedMutex lock(&mutex);
        if (previewTarget) {
            previewTarget->InvalidatePreview();
        }
    }

    const Print_Advanced_Data& Advanced() const { return advanced; }

    HRESULT STDMETHODCALLTYPE GetPreviewPageCollection(IPrintDocumentPackageTarget* packageTarget,
                                                       IPrintPreviewPageCollection** collection) override {
        if (!packageTarget || !collection) {
            return E_INVALIDARG;
        }
        *collection = nullptr;
        HRESULT hr = packageTarget->GetPackageTarget(ID_PREVIEWPACKAGETARGET_DXGI, IID_PPV_ARGS(&previewTarget));
        if (SUCCEEDED(hr)) {
            hr = QueryInterface(IID_PPV_ARGS(collection));
        }
        logf("Win11 print: GetPreviewPageCollection hr=0x%08x\n", (uint)hr);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE Paginate(UINT32, IInspectable* options) override {
        if (!options || !previewTarget) {
            return E_INVALIDARG;
        }
        ScopedMutex lock(&mutex);
        ReadAdvancedOptions(options);
        ReadPageRanges(options);
        HRESULT hr = options->QueryInterface(IID_PPV_ARGS(&previewOptions));
        if (SUCCEEDED(hr)) {
            hr = previewTarget->InvalidatePreview();
        }
        if (SUCCEEDED(hr)) {
            hr = previewTarget->SetJobPageCount(PageCountType::FinalPageCount, (UINT32)engine->PageCount());
        }
        logf("Win11 print: Paginate pages=%d first=%d hr=0x%08x\n", len(pages), FirstPage(), (uint)hr);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE MakePage(UINT32 desiredJobPage, float width, float height) override {
        if (!previewTarget || width <= 0 || height <= 0) {
            return E_INVALIDARG;
        }
        ScopedMutex lock(&mutex);
        // a page of the preview is that page of the document
        int pageNo = desiredJobPage == JOB_PAGE_APPLICATION_DEFINED ? PreviewStartPage() : (int)desiredJobPage;
        if (pageNo < 1 || pageNo > engine->PageCount() || !previewOptions) {
            return E_INVALIDARG;
        }
        UINT32 jobPage = (UINT32)pageNo;

        Printing::PrintPageDescription description{};
        HRESULT hr = previewOptions->GetPageDescription(jobPage, &description);
        if (FAILED(hr)) {
            return hr;
        }
        float scale = std::min(width / description.PageSize.Width, height / description.PageSize.Height);
        float renderDpi = std::max(24.f, previewDpi * scale);

        ComPtr<ID3D11Texture2D> texture;
        ComPtr<IDXGISurface> surface;
        ComPtr<ID2D1DeviceContext> context;
        hr = graphics.CreatePreviewSurface(width, height, previewDpi, &texture, &surface, &context);
        if (FAILED(hr)) {
            return hr;
        }
        context->BeginDraw();
        context->Clear(D2D1::ColorF(D2D1::ColorF::White));
        context->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
        hr = DrawPage(context.Get(), pageNo, description, renderDpi);
        ComPtr<ID2D1SolidColorBrush> veil;
        bool isPrinted = VecFind(pages, pageNo) >= 0;
        if (SUCCEEDED(hr) && !isPrinted && SUCCEEDED(context->CreateSolidColorBrush(kUnprintedPageVeil, &veil))) {
            // the preview also shows the pages outside of the picked range
            D2D1_RECT_F paper = D2D1::RectF(0, 0, description.PageSize.Width, description.PageSize.Height);
            context->FillRectangle(paper, veil.Get());
        }
        HRESULT drawHr = context->EndDraw();
        if (SUCCEEDED(hr)) {
            hr = drawHr;
        }
        if (SUCCEEDED(hr)) {
            hr = previewTarget->DrawPage(jobPage, surface.Get(), previewDpi, previewDpi);
        }
        if (FAILED(hr)) {
            logf("Win11 print: MakePage %d failed: 0x%08x\n", (int)jobPage, (uint)hr);
            return hr;
        }
        previewPage = pageNo;
        return hr;
    }

    HRESULT STDMETHODCALLTYPE MakeDocument(IInspectable* options, IPrintDocumentPackageTarget* packageTarget) override {
        if (!options || !packageTarget) {
            return E_INVALIDARG;
        }
        ScopedMutex lock(&mutex);
        ReadAdvancedOptions(options);
        ReadPageRanges(options);
        logf("Win11 print: MakeDocument pages=%d first=%d\n", len(pages), FirstPage());
        ComPtr<Printing::IPrintTaskOptionsCore> optionCore;
        HRESULT hr = options->QueryInterface(IID_PPV_ARGS(&optionCore));
        if (FAILED(hr)) {
            return hr;
        }

        Printing::PrintPageDescription firstDescription{};
        hr = optionCore->GetPageDescription(1, &firstDescription);
        if (FAILED(hr)) {
            // without it rasterDpi would come from a zeroed description, i.e. we'd
            // silently print everything at the 96 dpi floor
            return hr;
        }
        float rasterDpi = (float)std::min(firstDescription.DpiX, firstDescription.DpiY);
        rasterDpi = std::max(96.f, std::min(kMaxRasterDpi, rasterDpi));
        ComPtr<ID2D1PrintControl> printControl;
        hr = graphics.CreatePrintControl(packageTarget, rasterDpi, &printControl);

        for (UINT32 jobPage = 1; SUCCEEDED(hr) && jobPage <= (UINT32)len(pages); jobPage++) {
            Printing::PrintPageDescription description{};
            hr = optionCore->GetPageDescription(jobPage, &description);
            ComPtr<ID2D1DeviceContext> context;
            if (SUCCEEDED(hr)) {
                hr = graphics.CreateDeviceContext(&context);
            }
            ComPtr<ID2D1CommandList> commands;
            if (SUCCEEDED(hr)) {
                hr = context->CreateCommandList(&commands);
            }
            if (SUCCEEDED(hr)) {
                context->SetTarget(commands.Get());
                context->BeginDraw();
                context->Clear(D2D1::ColorF(D2D1::ColorF::White));
                hr = DrawPage(context.Get(), DocumentPage(jobPage), description, rasterDpi);
                HRESULT drawHr = context->EndDraw();
                if (SUCCEEDED(hr)) {
                    hr = drawHr;
                }
            }
            if (SUCCEEDED(hr)) {
                hr = commands->Close();
            }
            if (SUCCEEDED(hr)) {
                D2D1_SIZE_F pageSize = D2D1::SizeF(description.PageSize.Width, description.PageSize.Height);
                hr = printControl->AddPage(commands.Get(), pageSize, nullptr);
            }
        }
        if (printControl) {
            HRESULT closeHr = printControl->Close();
            if (SUCCEEDED(hr)) {
                hr = closeHr;
            }
        }
        return hr;
    }
};

// WinRT is initialized on the UI thread (the only thread that opens the print
// dialog) and left initialized: the print pipeline outlives the session that
// started it, so uninitializing when a session goes away would pull the ground
// from under a job that is still running.
static HRESULT EnsureWinRt() {
    if (!gWinRt.Load()) {
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }
    static bool initialized = false;
    if (initialized) {
        return S_OK;
    }
    HRESULT hr = gWinRt.roInitialize(RO_INIT_SINGLETHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        return hr;
    }
    initialized = true;
    return S_OK;
}

class Win11PrintSession {
    HWND hwnd = nullptr;
    EventRegistrationToken token{};
    ComPtr<IPrintManagerInterop> interop;
    ComPtr<Printing::IPrintManager> manager;
    ComPtr<PrintRequestedHandler> requestedHandler;
    ComPtr<PrintDocumentSource> source;
    ComPtr<OptDetails::IPrintTaskOptionDetails> optionDetails;
    EventRegistrationToken optionToken{};
    WStr jobTitle;

    // Sumatra's Advanced print options go into the dialog's "More settings"
    // pane as custom options; PrintDocumentSource reads them back when it lays
    // the pages out. The printer's own settings are standard options the dialog
    // already knows how to show; ShowAdvancedOptions says which (kStdOptions).
    // The rest of Print_Advanced_Data has no equivalent here: the two
    // paper-size options work by rewriting a DEVMODE, which the system owns
    // in this path.
    HRESULT AddAdvancedOptions(Printing::IPrintTaskOptionsCore* options) {
        ComPtr<OptDetails::IPrintTaskOptionDetails> details;
        HRESULT hr = GetOptionDetails(options, details);
        if (FAILED(hr)) {
            return hr;
        }
        const Print_Advanced_Data& advanced = source->Advanced();

        ComPtr<OptDetails::IPrintTaskOptionDetails2> details2;
        hr = details.As(&details2);
        ComPtr<OptDetails::IPrintOptionDetails> centerOption;
        if (SUCCEEDED(hr)) {
            ScopedHStr id(kOptCenterHorizontally);
            ScopedHStr name(OptionLabelTemp(Tr("Center page hori&zontally on the paper")).s);
            hr = details2->CreateToggleOption(id.h, name.h, &centerOption);
        }
        if (SUCCEEDED(hr)) {
            SetOptionBool(centerOption.Get(), advanced.centerHorizontally);
        }

        ComPtr<OptDetails::IPrintOptionDetails> autoRotateOption;
        if (SUCCEEDED(hr)) {
            ScopedHStr id(kOptAutoRotate);
            ScopedHStr name(OptionLabelTemp(Tr("Rotate &wide pages to fit the paper")).s);
            hr = details2->CreateToggleOption(id.h, name.h, &autoRotateOption);
        }
        if (SUCCEEDED(hr)) {
            SetOptionBool(autoRotateOption.Get(), advanced.autoRotate);
        }

        ComPtr<OptDetails::IPrintOptionDetails> rotateOption;
        if (SUCCEEDED(hr)) {
            ScopedHStr id(kOptExtraRotation);
            ScopedHStr name(OptionLabelTemp(Tr("&Rotate printout:")).s);
            hr = details->CreateItemListOption(id.h, name.h, &rotateOption);
        }
        if (SUCCEEDED(hr)) {
            ComPtr<OptDetails::IPrintCustomItemListOptionDetails> items;
            hr = rotateOption.As(&items);
            for (int i = 0; SUCCEEDED(hr) && i < dimofi(kRotationItems); i++) {
                ScopedHStr itemId(kRotationItems[i]);
                // "None", then the degrees, matching the Advanced page
                ScopedHStr name(i == 0 ? ToWStrTemp(Tr("None")).s : ToWStrTemp(fmt("%d°", i * 90)).s);
                hr = items->AddItem(itemId.h, name.h);
            }
        }
        if (SUCCEEDED(hr)) {
            int idx = (advanced.extraRotation / 90) % dimofi(kRotationItems);
            SetOptionStr(rotateOption.Get(), kRotationItems[idx]);
        }

        ComPtr<OptDetails::IPrintOptionDetails> scaleOption;
        if (SUCCEEDED(hr)) {
            ScopedHStr id(kOptPageScaling);
            ScopedHStr name(ToWStrTemp(Tr("Page scaling")).s);
            hr = details->CreateItemListOption(id.h, name.h, &scaleOption);
        }
        if (SUCCEEDED(hr)) {
            ComPtr<OptDetails::IPrintCustomItemListOptionDetails> items;
            hr = scaleOption.As(&items);
            for (int i = 0; SUCCEEDED(hr) && i < dimofi(kScaleItems); i++) {
                ScopedHStr itemId(kScaleItems[i].id);
                ScopedHStr name(OptionLabelTemp(Tr(kScaleItems[i].label)).s);
                hr = items->AddItem(itemId.h, name.h);
            }
        }
        if (SUCCEEDED(hr)) {
            SetOptionStr(scaleOption.Get(), kScaleItems[ScaleItemIndex(advanced.scale)].id);
        }

        ComPtr<OptDetails::IPrintOptionDetails> alignOption;
        if (SUCCEEDED(hr)) {
            ScopedHStr id(kOptPageAlign);
            ScopedHStr name(OptionLabelTemp(Tr("Page position:")).s);
            hr = details->CreateItemListOption(id.h, name.h, &alignOption);
        }
        if (SUCCEEDED(hr)) {
            ComPtr<OptDetails::IPrintCustomItemListOptionDetails> items;
            hr = alignOption.As(&items);
            for (int i = 0; SUCCEEDED(hr) && i < dimofi(kAlignItems); i++) {
                ScopedHStr itemId(kAlignItems[i]);
                ScopedHStr name(ToWStrTemp(Tr(kAlignLabels[i])).s);
                hr = items->AddItem(itemId.h, name.h);
            }
        }
        if (SUCCEEDED(hr)) {
            SetOptionStr(alignOption.Get(), kAlignItems[(int)advanced.align]);
        }
        if (FAILED(hr)) {
            return hr;
        }

        hr = ShowAdvancedOptions(options);
        if (FAILED(hr)) {
            return hr;
        }

        ComPtr<PrintDocumentSource> retainedSource = source;
        auto handler =
            Callback<OptionChangedHandler>([retainedSource](OptDetails::IPrintTaskOptionDetails*,
                                                            OptDetails::IPrintTaskOptionChangedEventArgs*) -> HRESULT {
                retainedSource->InvalidatePreview();
                return S_OK;
            });
        if (!handler) {
            return E_OUTOFMEMORY;
        }
        if (optionDetails && optionToken.value) {
            optionDetails->remove_OptionChanged(optionToken);
            optionToken.value = 0;
        }
        optionDetails = details;
        return details->add_OptionChanged(handler.Get(), &optionToken);
    }

    // adds our options, plus the printer's own, to what the dialog shows
    HRESULT ShowAdvancedOptions(Printing::IPrintTaskOptionsCore* options) {
        ComPtr<Printing::IPrintTaskOptionsCoreUIConfiguration> config;
        HRESULT hr = options->QueryInterface(IID_PPV_ARGS(&config));
        ComPtr<__FIVector_1_HSTRING> displayed;
        if (SUCCEEDED(hr)) {
            hr = config->get_DisplayedOptions(&displayed);
        }
        if (FAILED(hr)) {
            return hr;
        }

        ComPtr<Printing::IStandardPrintTaskOptionsStatic> standard;
        HRESULT stdHr = GetActivationFactory(RuntimeClass_Windows_Graphics_Printing_StandardPrintTaskOptions, standard);
        if (SUCCEEDED(stdHr)) {
            // the list *is* what the dialog shows, so replace it rather than
            // appending to it: Windows seeds it with a few options and we want
            // all of them. Appending a name that's already there would show it
            // twice, and comparing HSTRINGs to find out costs more than this
            displayed->Clear();
            for (StdOptionGetter getter : kStdOptions) {
                HSTRING name = nullptr;
                if (SUCCEEDED((standard.Get()->*getter)(&name)) && name) {
                    displayed->Append(name);
                    gWinRt.windowsDeleteString(name);
                }
            }
            // added after Windows 10 1803, so it lives on its own interface
            ComPtr<Printing::IStandardPrintTaskOptionsStatic3> standard3;
            if (SUCCEEDED(standard.As(&standard3))) {
                HSTRING ranges = nullptr;
                if (SUCCEEDED(standard3->get_CustomPageRanges(&ranges)) && ranges) {
                    displayed->Append(ranges);
                    gWinRt.windowsDeleteString(ranges);
                }
            }
        }
        ScopedHStr center(kOptCenterHorizontally);
        displayed->Append(center.h);
        ScopedHStr autoRotate(kOptAutoRotate);
        displayed->Append(autoRotate.h);
        ScopedHStr rotate(kOptExtraRotation);
        displayed->Append(rotate.h);
        ScopedHStr scale(kOptPageScaling);
        displayed->Append(scale.h);
        ScopedHStr align(kOptPageAlign);
        displayed->Append(align.h);
        return S_OK;
    }

    HRESULT OnPrintRequested(Printing::IPrintTaskRequestedEventArgs* args) {
        logf("Win11 print: PrintTaskRequested\n");
        ComPtr<Printing::IPrintTaskRequest> request;
        HRESULT hr = args->get_Request(&request);
        ComPtr<Printing::IPrintTaskSourceRequestedHandler> sourceHandler;
        if (SUCCEEDED(hr)) {
            ComPtr<PrintDocumentSource> retainedSource = source;
            sourceHandler = Callback<Printing::IPrintTaskSourceRequestedHandler>(
                [retainedSource](Printing::IPrintTaskSourceRequestedArgs* sourceArgs) -> HRESULT {
                    ComPtr<Printing::IPrintDocumentSource> documentSource;
                    HRESULT sourceHr = retainedSource.As(&documentSource);
                    if (SUCCEEDED(sourceHr)) {
                        sourceHr = sourceArgs->SetSource(documentSource.Get());
                    }
                    if (FAILED(sourceHr)) {
                        logf("Win11 print: SetSource failed: 0x%08x\n", (uint)sourceHr);
                    }
                    return sourceHr;
                });
            if (!sourceHandler) {
                hr = E_OUTOFMEMORY;
            }
        }

        HSTRING title = nullptr;
        if (SUCCEEDED(hr)) {
            hr = gWinRt.windowsCreateString(jobTitle.s, (UINT32)len(jobTitle), &title);
        }
        ComPtr<Printing::IPrintTask> task;
        if (SUCCEEDED(hr)) {
            hr = request->CreatePrintTask(title, sourceHandler.Get(), &task);
        }
        if (title) {
            gWinRt.windowsDeleteString(title);
        }

        ComPtr<Printing::IPrintTaskOptionsCore> options;
        if (SUCCEEDED(hr)) {
            hr = task->get_Options(&options);
        }
        ComPtr<Printing::IPrintTaskOptions2> options2;
        if (SUCCEEDED(hr) && SUCCEEDED(options.As(&options2))) {
            ComPtr<Printing::IPrintPageRangeOptions> rangeOptions;
            if (SUCCEEDED(options2->get_PageRangeOptions(&rangeOptions))) {
                rangeOptions->put_AllowAllPages(true);
                rangeOptions->put_AllowCurrentPage(true);
                rangeOptions->put_AllowCustomSetOfPages(true);
            }
        }
        if (SUCCEEDED(hr)) {
            // losing these costs the extra options, not the print job
            HRESULT optHr = AddAdvancedOptions(options.Get());
            if (FAILED(optHr)) {
                logf("Win11 print: advanced options unavailable: 0x%08x\n", (uint)optHr);
            }
        }
        ComPtr<Printing::IPrintTask2> task2;
        if (SUCCEEDED(hr) && SUCCEEDED(task.As(&task2))) {
            task2->put_IsPreviewEnabled(true);
        }
        if (FAILED(hr)) {
            logf("Win11 print: PrintTaskRequested failed: 0x%08x\n", (uint)hr);
        }
        return hr;
    }

  public:
    // Only our own references go away here. The WinRT print pipeline keeps its
    // own on the document source, so this is safe even while a job is still
    // spooling -- as long as we don't tear WinRT down under it, which is why
    // EnsureWinRt() initializes once per process and never uninitializes.
    ~Win11PrintSession() {
        if (manager && token.value) {
            manager->remove_PrintTaskRequested(token);
        }
        if (optionDetails && optionToken.value) {
            optionDetails->remove_OptionChanged(optionToken);
        }
        wstr::Free(jobTitle);
    }

    HRESULT Initialize(HWND hwnd, EngineBase* engine, int currentPage, PrintScaleAdv scale, float previewDpi,
                       bool mirror) {
        HRESULT hr = EnsureWinRt();
        if (FAILED(hr)) {
            logf("Win11 print: EnsureWinRt failed: 0x%08x\n", (uint)hr);
            return hr;
        }

        EngineBase* printEngine = engine->Clone();
        if (!printEngine && engine->FilePath()) {
            printEngine = CreateEngineFromFile(engine->FilePath(), nullptr, false);
        }
        if (!printEngine) {
            printEngine = engine;
            printEngine->AddRef();
        }
        hr = MakeAndInitialize<PrintDocumentSource>(&source, printEngine, currentPage, scale, previewDpi, mirror);
        printEngine->Release();
        if (FAILED(hr)) {
            logf("Win11 print: PrintDocumentSource initialization failed: 0x%08x\n", (uint)hr);
            return hr;
        }

        this->hwnd = hwnd;
        TempStr baseName = path::GetBaseNameTemp(engine->FilePath());
        jobTitle = wstr::Dup(ToWStrTemp(baseName ? baseName : StrL("SumatraPDF document")));

        hr = GetActivationFactory(RuntimeClass_Windows_Graphics_Printing_PrintManager, interop);
        if (SUCCEEDED(hr)) {
            hr = interop->GetForWindow(hwnd, IID_PPV_ARGS(&manager));
        }
        if (SUCCEEDED(hr)) {
            requestedHandler = Callback<PrintRequestedHandler>(
                [this](Printing::IPrintManager*, Printing::IPrintTaskRequestedEventArgs* args) -> HRESULT {
                    return OnPrintRequested(args);
                });
            if (!requestedHandler) {
                hr = E_OUTOFMEMORY;
            }
        }
        if (SUCCEEDED(hr)) {
            hr = manager->add_PrintTaskRequested(requestedHandler.Get(), &token);
        }
        if (FAILED(hr)) {
            logf("Win11 print: session initialization failed: 0x%08x\n", (uint)hr);
        }
        return hr;
    }

    HRESULT Show(MainWindow* win) {
        u64 lifetimeId = win->lifetimeId;
        ComPtr<__FIAsyncOperation_1_boolean> operation;
        HRESULT hr = interop->ShowPrintUIForWindowAsync(hwnd, IID_PPV_ARGS(&operation));
        logf("Win11 print: ShowPrintUIForWindowAsync result=0x%08x operation=%p\n", (uint)hr, operation.Get());
        if (FAILED(hr)) {
            return hr;
        }
        if (!operation) {
            return E_FAIL;
        }

        // a successful call only means the request went out. The operation
        // completes with false (or fails) when the host process couldn't put the
        // dialog up, which is otherwise silent -- printing just does nothing
        auto completed = Callback<__FIAsyncOperationCompletedHandler_1_boolean>(
            [win, lifetimeId](__FIAsyncOperation_1_boolean* op, Foundation::AsyncStatus status) -> HRESULT {
                boolean shown = false;
                HRESULT opHr = op->GetResults(&shown);
                logf("Win11 print: ShowPrintUI done status=%d shown=%d hr=0x%08x\n", (int)status, (int)shown,
                     (uint)opHr);
                if (status == Foundation::AsyncStatus::Completed && shown) {
                    return S_OK;
                }
                gWin11PrintUnavailable = true;
                PostForWindow(win, lifetimeId, PrintCurrentFileDeferred, "Win11PrintFallback");
                return S_OK;
            });
        if (!completed) {
            return E_OUTOFMEMORY;
        }
        return operation->put_Completed(completed.Get());
    }
};

static Win11PrintSession* gPrintSession = nullptr;

// The modern print dialog with the preview pane is Windows 11 (build 22000+).
// Windows 10 shows the old UWP print flyout for the same API, which is a step
// down from PrintDlgEx, so everything before 11 keeps the classic dialog.
static bool IsWin11OrGreater() {
    OSVERSIONINFOEX ver{};
    if (!GetOsVersion(ver)) {
        return false;
    }
    if (ver.dwMajorVersion != 10) {
        return ver.dwMajorVersion > 10;
    }
    return ver.dwBuildNumber >= kWin11Build;
}

bool TryPrintCurrentFileWin11(MainWindow* win, HWND hwndFrame, PrintScaleAdv defaultScale) {
    if (!IsWin11OrGreater()) {
        logf("Win11 print: unavailable before Windows 11\n");
        return false;
    }
    if (gWin11PrintUnavailable) {
        logf("Win11 print: unavailable, disabled for this session\n");
        return false;
    }
    // the host process runs at medium integrity and refuses an elevated client:
    // the dialog flashes and vanishes (issue #6156)
    if (IsProcessRunningElevated()) {
        logf("Win11 print: unavailable, process is elevated\n");
        gWin11PrintUnavailable = true;
        return false;
    }
    if (!win || !hwndFrame || !win->AsFixed() || !win->CurrentTab()) {
        logf("Win11 print: unavailable, invalid window or document\n");
        return false;
    }
    if (win->CurrentTab()->selectionOnPage) {
        logf("Win11 print: unavailable for selection\n");
        return false;
    }
    EngineBase* engine = win->AsFixed()->GetEngine();
    if (!engine) {
        logf("Win11 print: unavailable, no engine\n");
        return false;
    }

    HDC hdc = GetDC(hwndFrame);
    float previewDpi = hdc ? (float)GetDeviceCaps(hdc, LOGPIXELSX) : 96.f;
    if (hdc) {
        ReleaseDC(hwndFrame, hdc);
    }
    previewDpi = std::max(96.f, std::min(240.f, previewDpi));
    logf("Win11 print: start file='%s' page=%d previewDpi=%g\n", engine->FilePath(), win->AsFixed()->CurrentPageNo(),
         previewDpi);

    delete gPrintSession;
    gPrintSession = new Win11PrintSession();
    HRESULT hr = gPrintSession->Initialize(hwndFrame, engine, win->AsFixed()->CurrentPageNo(), defaultScale, previewDpi,
                                           win->AsFixed()->GetMirror());
    if (SUCCEEDED(hr)) {
        hr = gPrintSession->Show(win);
    }
    if (FAILED(hr)) {
        logf("Windows print dialog unavailable: 0x%08x\n", (uint)hr);
        delete gPrintSession;
        gPrintSession = nullptr;
        return false;
    }
    return true;
}

void ShutdownWin11Printing() {
    delete gPrintSession;
    gPrintSession = nullptr;
}

#else

#include "PrintWin11.h"

bool TryPrintCurrentFileWin11(MainWindow*, HWND, PrintScaleAdv) {
    return false;
}

void ShutdownWin11Printing() {}

#endif
