/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// --- shared by DocumentPropertiesCommon.cpp and each app's DocumentProperties.cpp ---

TempStr FormatPageSizeTemp(EngineBase* engine, int pageNo, int rotation);
TempStr FormatPageSizeShortTemp(EngineBase* engine, int pageNo, int rotation);
TempStr FormatSizeInLocaleUnitTemp(SizeF sizeInches);
TempStr FormatPermissionsTemp(DocController* ctrl);
void AppendProp(str::Builder& out, Str key, Str value);
void AppendPdfFileStructure(str::Builder& out, Str fstruct, Str filePath);
void GetAllProps(DocController* ctrl, Props& propsOut);
void AppendFileType(str::Builder& out, Str path);
void AppendReadingDirection(str::Builder& out, DisplayModel* dm);
void EndWithSingleNewline(str::Builder& b);
void AlignPropertiesText(str::Builder& text);

TempStr AddTimeZone(TempStr s, int timeZone);
void GetPropsText(DocController* ctrl, str::Builder& out);

void AppendDateProp(str::Builder& out, Str key, Str val, bool isPdfDate);

#if OS_WIN
void AppendCertsText(str::Builder& out, PdfSigCert* certs);
TempStr FileTimeLocalTemp(const FILETIME& ft);
#endif

struct EutlUpdateJob {
    // who asked: orig keeps the dialog's window, ng the main window
    HWND hwnd = nullptr;
    MainWindow* win = nullptr;
    bool ok = false;
    // started by itself: says nothing to the user, the text just gets refreshed
    bool silent = false;
    bool update = true;
    bool refreshed = false;
    // also ask the CAs about its signatures
    EngineBase* engine = nullptr;
    Str msg;
    // set from the UI thread by CancelEutlUpdate(); the worker polls it
    AtomicBool cancel = 0;
};
void EutlUpdateThread(EutlUpdateJob* job);
// implemented by each app
void OnEutlUpdateDone(EutlUpdateJob* job);

// a user-started update registers here so the Cancel link in its progress
// notification can find it; silent updates never register
void EutlUpdateRegisterJob(EutlUpdateJob* job);
void EutlUpdateUnregisterJob(EutlUpdateJob* job);
// removes the progress notification, if one is showing
void EutlUpdateHideProgress(MainWindow* win);

// the properties window the fonts are for: an HWND in orig, the main window in ng
struct GetFontsResult {
    HWND hwnd = nullptr;
    MainWindow* win = nullptr;
    // which Properties showing the scan was started for (ng)
    int showNo = 0;
    str::Builder fontsText;
};

struct GetFontsData {
    HWND hwnd = nullptr;
    MainWindow* win = nullptr;
    int showNo = 0;
    EngineBase* engine = nullptr;
};
void GetFontsThread(GetFontsData* data);
// implemented by each app
void OnGetFontsFinished(GetFontsResult* result);
