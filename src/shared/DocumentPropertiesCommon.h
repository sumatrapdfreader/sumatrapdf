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
    // set on the ui thread by the Cancel link, read by the downloads
    AtomicBool cancel = 0;
};
void StartEutlUpdateJob(EutlUpdateJob* job);
// implemented by each app
void OnEutlUpdateDone(EutlUpdateJob* job);
// on the ui thread, as an update fetches the national lists: refresh the label
// of a button that is updating (implemented by each app)
void OnEutlUpdateProgress();
// what the button says: its action, or how far the update it started got
// (job: the one it started, null when none runs)
TempStr EutlUpdateButtonLabelTemp(EutlUpdateJob* job);
bool EutlUpdateIsCanceled(EutlUpdateJob* job);
// the Cancel link next to the button
void EutlUpdateCancel(EutlUpdateJob* job);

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
void AppendPropertiesFonts(str::Builder& text, Str fonts, bool pending);
void GetFontsThread(GetFontsData* data);
// implemented by each app
void OnGetFontsFinished(GetFontsResult* result);
