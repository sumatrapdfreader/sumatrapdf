/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"

#if OS_WIN
#include "base/File.h"
#include "base/GuessFileType.h"
#include "base/Win.h"

#include <oleauto.h>

#include "SumatraLog.h"

// Late-bound Office automation adapted from SumatraPDF Plus.
enum class OfficeApp {
    Writer,
    Presentation
};
static RecursiveMutex gOfficeAutomationLock;

static HRESULT OfficeInvoke(IDispatch* object, const WCHAR* name, WORD flags, VARIANT* args = nullptr, UINT count = 0,
                            VARIANT* result = nullptr) {
    DISPID id = 0;
    LPOLESTR member = const_cast<LPOLESTR>(name);
    HRESULT hr = object->GetIDsOfNames(IID_NULL, &member, 1, LOCALE_USER_DEFAULT, &id);
    if (FAILED(hr)) {
        return hr;
    }
    DISPPARAMS params{};
    params.rgvarg = args;
    params.cArgs = count;
    DISPID propertyPut = DISPID_PROPERTYPUT;
    if (flags == DISPATCH_PROPERTYPUT) {
        params.cNamedArgs = 1;
        params.rgdispidNamedArgs = &propertyPut;
    }
    return object->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &params, result, nullptr, nullptr);
}

static VARIANT OfficeNumber(LONG value) {
    VARIANT arg{};
    arg.vt = VT_I4;
    arg.lVal = value;
    return arg;
}

static VARIANT OfficeBool(VARIANT_BOOL value) {
    VARIANT arg{};
    arg.vt = VT_BOOL;
    arg.boolVal = value;
    return arg;
}

static IDispatch* OfficeObject(IDispatch* parent, const WCHAR* name, WORD flags, VARIANT* args = nullptr,
                               UINT count = 0) {
    VARIANT result{};
    HRESULT hr = OfficeInvoke(parent, name, flags, args, count, &result);
    if (SUCCEEDED(hr) && result.vt == VT_DISPATCH) {
        return result.pdispVal;
    }
    VariantClear(&result);
    return nullptr;
}

static IDispatch* OpenOfficeDocument(IDispatch* collection, OfficeApp app, Str source) {
    VARIANT filename{};
    filename.vt = VT_BSTR;
    filename.bstrVal = SysAllocString(ToWStrTemp(source).s);
    if (!filename.bstrVal) {
        return nullptr;
    }
    defer {
        VariantClear(&filename);
    };
    // IDispatch argument order is reversed. Word: AddToRecentFiles, ReadOnly,
    // ConfirmConversions, FileName. PowerPoint: WithWindow, Untitled, ReadOnly, FileName.
    constexpr LONG kMsoFalse = 0;
    constexpr LONG kMsoTrue = -1;
    VARIANT args[] = {OfficeBool(VARIANT_FALSE), OfficeBool(VARIANT_TRUE), OfficeBool(VARIANT_FALSE), filename};
    if (app == OfficeApp::Presentation) {
        args[0] = OfficeNumber(kMsoFalse);
        args[1] = OfficeNumber(kMsoFalse);
        args[2] = OfficeNumber(kMsoTrue);
    }
    return OfficeObject(collection, L"Open", DISPATCH_METHOD, args, dimofi(args));
}

static bool ExportOfficeDocument(IDispatch* document, OfficeApp app, Str dst) {
    constexpr LONG kWordPdfFormat = 17;
    constexpr LONG kPowerPointPdfFormat = 32;
    LONG format = app == OfficeApp::Presentation ? kPowerPointPdfFormat : kWordPdfFormat;
    VARIANT args[] = {OfficeNumber(format), {}};
    args[1].vt = VT_BSTR;
    args[1].bstrVal = SysAllocString(ToWStrTemp(dst).s);
    if (!args[1].bstrVal) {
        return false;
    }
    defer {
        VariantClear(&args[1]);
    };
    if (app == OfficeApp::Writer &&
        SUCCEEDED(OfficeInvoke(document, L"ExportAsFixedFormat", DISPATCH_METHOD, args, dimofi(args)))) {
        return true;
    }
    return SUCCEEDED(OfficeInvoke(document, L"SaveAs", DISPATCH_METHOD, args, dimofi(args)));
}

static bool HasOpenOfficeDocuments(IDispatch* collection) {
    VARIANT count{};
    HRESULT hr = OfficeInvoke(collection, L"Count", DISPATCH_PROPERTYGET, nullptr, 0, &count);
    bool empty = SUCCEEDED(hr) && count.vt == VT_I4 && count.lVal == 0;
    VariantClear(&count);
    return !empty;
}

static bool ConvertWithOffice(const WCHAR* progId, OfficeApp kind, Str src, Str dst) {
    CLSID clsid{};
    if (FAILED(CLSIDFromProgID(progId, &clsid))) {
        return false;
    }
    IUnknown* existing = nullptr;
    bool alreadyRunning = SUCCEEDED(GetActiveObject(clsid, nullptr, &existing));
    if (existing) {
        existing->Release();
    }
    IDispatch* app = nullptr;
    HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&app));
    if (FAILED(hr)) {
        return false;
    }
    AutoRelease releaseApp(app);
    const WCHAR* documents = kind == OfficeApp::Presentation ? L"Presentations" : L"Documents";
    IDispatch* collection = OfficeObject(app, documents, DISPATCH_PROPERTYGET);
    if (!collection) {
        return false;
    }
    AutoRelease releaseCollection(collection);
    bool canQuit = !alreadyRunning && !HasOpenOfficeDocuments(collection);
    defer {
        if (canQuit && !HasOpenOfficeDocuments(collection)) {
            OfficeInvoke(app, L"Quit", DISPATCH_METHOD);
        }
    };

    VARIANT previousSecurity{};
    hr = OfficeInvoke(app, L"AutomationSecurity", DISPATCH_PROPERTYGET, nullptr, 0, &previousSecurity);
    defer {
        VariantClear(&previousSecurity);
    };
    constexpr LONG kMsoDisableMacros = 3;
    VARIANT security = OfficeNumber(kMsoDisableMacros);
    if (FAILED(hr) || FAILED(OfficeInvoke(app, L"AutomationSecurity", DISPATCH_PROPERTYPUT, &security, 1))) {
        return false;
    }
    defer {
        OfficeInvoke(app, L"AutomationSecurity", DISPATCH_PROPERTYPUT, &previousSecurity, 1);
    };

    VARIANT previousAlerts{};
    HRESULT alertsHr = OfficeInvoke(app, L"DisplayAlerts", DISPATCH_PROPERTYGET, nullptr, 0, &previousAlerts);
    defer {
        VariantClear(&previousAlerts);
    };
    constexpr LONG kWordAlertsNone = 0;
    constexpr LONG kPowerPointAlertsNone = 1;
    VARIANT alerts = OfficeNumber(kind == OfficeApp::Writer ? kWordAlertsNone : kPowerPointAlertsNone);
    bool restoreAlerts =
        SUCCEEDED(alertsHr) && SUCCEEDED(OfficeInvoke(app, L"DisplayAlerts", DISPATCH_PROPERTYPUT, &alerts, 1));
    defer {
        if (restoreAlerts) {
            OfficeInvoke(app, L"DisplayAlerts", DISPATCH_PROPERTYPUT, &previousAlerts, 1);
        }
    };

    IDispatch* doc = OpenOfficeDocument(collection, kind, src);
    if (!doc) {
        return false;
    }
    AutoRelease releaseDoc(doc);
    defer {
        constexpr LONG kWordDoNotSaveChanges = 0;
        VARIANT noSave = OfficeNumber(kWordDoNotSaveChanges);
        if (kind == OfficeApp::Presentation) {
            OfficeInvoke(doc, L"Close", DISPATCH_METHOD);
        } else {
            OfficeInvoke(doc, L"Close", DISPATCH_METHOD, &noSave, 1);
        }
    };
    return ExportOfficeDocument(doc, kind, dst);
}

Str ConvertOfficeToPdf(Str path, FileType kind) {
    if (!file::Exists(path)) {
        return {};
    }
    ScopedRecursiveMutex scope(&gOfficeAutomationLock);
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE) {
        return {};
    }
    defer {
        if (SUCCEEDED(init)) {
            CoUninitialize();
        }
    };

    Str reserved = str::Dup(GetTempFilePathTemp(StrL("smo")));
    if (len(reserved) == 0) {
        return {};
    }
    Str dst = str::Dup(str::JoinTemp(reserved, StrL(".pdf")));
    Str src = str::Dup(path::NormalizeTemp(path));
    defer {
        file::Delete(dst);
        file::Delete(reserved);
        str::Free(dst);
        str::Free(reserved);
        str::Free(src);
    };
    if (len(src) == 0) {
        return {};
    }
    bool presentation = kind == FileType::Ppt || kind == FileType::Pptx || kind == FileType::Dps;
    OfficeApp app = presentation ? OfficeApp::Presentation : OfficeApp::Writer;
    const WCHAR* microsoft = presentation ? L"PowerPoint.Application" : L"Word.Application";
    const WCHAR* kingsoft = presentation ? L"Kwpp.Application" : L"Kwps.Application";
    const WCHAR* wps = presentation ? L"Wpp.Application" : L"Wps.Application";
    const WCHAR* providers[] = {microsoft, kingsoft, wps};
    if (kind == FileType::Dps || kind == FileType::Wps) {
        providers[0] = kingsoft;
        providers[1] = wps;
        providers[2] = microsoft;
    }
    for (const WCHAR* provider : providers) {
        if (ConvertWithOffice(provider, app, src, dst)) {
            Str pdf = file::ReadFile(dst);
            if (GuessFileTypeFromData(pdf) == FileType::PDF) {
                return pdf;
            }
            str::Free(pdf);
        }
        file::Delete(dst);
    }
    logf("Office conversion failed for '%s'\n", path);
    return {};
}
#endif
