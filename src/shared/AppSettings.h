/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

/* enum from windowState */
enum {
    WIN_STATE_NORMAL = 1, /* use remembered position and size */
    WIN_STATE_MAXIMIZED,  /* ignore position and size, maximize the window */
    WIN_STATE_FULLSCREEN,
    WIN_STATE_MINIMIZED,
};

extern bool gDontSaveSettings;
extern bool gAppQuitting;

extern Vec<SessionData*>* gInitialSessionData;
extern int gInitialSessionDataGen;
extern void (*gRememberSessionStateFn)();

struct PlatformFont;
class EngineBase;

TempStr GetSettingsPathTemp();
TempStr GetSettingsFileNameTemp();

bool LoadSettings();
void OpenSettingsFile();
void ScheduleSaveSettings();
void FlushScheduledSaveSettings();
void SaveSettingsNow();
void ForceReloadSettings();
void ReloadDeferredSettings();
void ApplySettingsToOpenWindows();
void ApplyLineWeightSettings();
void CleanUpSettings();
void RegisterSettingsForFileChanges();
void UnregisterSettingsForFileChanges();
int GetAppFontSize();
int GetAppFontSizeForDpi(int dpi);
PlatformFont* GetAppFont();
PlatformFont* GetAppFontForDpi(int dpi);
int GetAppMenuFontSizeForDpi(int dpi);
PlatformFont* GetAppMenuFont();
PlatformFont* GetAppMenuFontForDpi(int dpi);
PlatformFont* GetAppBiggerFont();
int GetAnnotPopupFontSize();
int GetUserUiFontSize();
int GetUserTreeFontSize();
PlatformFont* GetAnnotPopupFontForDpi(int dpi);
PlatformFont* GetAppBiggerFontForDpi(int dpi);
PlatformFont* GetAppTreeFont();
PlatformFont* GetAppTreeFontForDpi(int dpi);
PlatformFont* GetAppTreeFontEx(bool bold, bool italic);
PlatformFont* GetAppTreeFontExForDpi(int dpi, bool bold, bool italic);
PlatformFont* GetAppSidebarLabelFont();
PlatformFont* GetAppSidebarLabelFontForDpi(int dpi);
bool IsMenuFontSizeDefault();

void ParseColorList(Str, Vec<Color>& out, int maxColors);
TempStr SerializeColorList(const Vec<Color>&);

TempStr ZoomLevelStr(float zoom);
TempStr ZoomLevelStrExact(float zoom);
float ParseZoomText(Str text, const Vec<float>& levels, float fallback);
// the command for each level the zoom buttons step through, in that order
Vec<int>* GetZoomStepCmdIds();
void CollectZoomLevels(Vec<float>& out, bool forChm);

extern Settings* gSettings;

bool* FindSettingsBoolSetting(Str name);
void ToggleSettingsBool(bool*);
const char** GetSettingsEnumValues(Str path);
bool SetSettingsValueFromStr(Str path, Str value);

struct FieldInfo;

// an editable leaf of gSettings, addressed by offset: a settings reload
// re-creates gSettings, so a pointer into it would dangle
struct SettingField {
    Str path;    // dotted, e.g. "FixedPageUI.TextColor"; temp-allocated
    Str comment; // doc comment from the settings metadata
    const FieldInfo* field = nullptr;
    int offset = 0;
};
void CollectSettingFields(Vec<SettingField>& out, bool forPolicy = false);
TempStr EnforcedSettingsPathTemp();
bool IsSettingEnforced(int offset);
bool IsSettingEnforced(const void* field);
void RestoreEnforcedSettings();
u8* SettingFieldPtr(int offset);

FileState* NewFileState(Str);
void DeleteFileState(FileState*);

// a document's per-file ebook settings are read on the thread that loads it,
// so a load that doesn't run on the UI thread needs its own copy (#4600).
// both are null-safe
FileEBookUI* NewFileEBookUI();
FileEBookUI* CopyFileEBookUI(const FileEBookUI*);
void DeleteFileEBookUI(FileEBookUI*);

Favorite* NewFavorite(Str pageNo, Str name = {}, Str pageLabel = {});
Favorite* NewFavorite(int pageNo, Str name = {}, Str pageLabel = {});
void DeleteFavorite(Favorite* fav);

Settings* NewSettings(Str);
enum class SerializeOpt;
Str SerializeSettings(Settings* prefs, Str prevData, SerializeOpt opt);
void DeleteSettings(Settings*);

SessionData* NewSessionData();
TabState* NewTabState(FileState*);
void DeleteTabState(TabState*);
TabState* CloneTabState(const TabState*);
void FreeSessionData(SessionData*);
void FreeSessionDataVec(Vec<SessionData*>*);
// A color setting's parse, done on first use and cached in the setting itself.
// The Theme*Color() accessors call these on every paint, so the already-parsed
// case has to be a load and a branch, not a call into another translation unit.
inline ParsedColor* GetParsedColor(ParsedColor& parsed) {
    if (!parsed.wasParsed) {
        ParseColor(parsed);
    }
    return &parsed;
}

inline Color GetParsedColor(ParsedColor& parsed, Color def) {
    if (!parsed.wasParsed) {
        ParseColor(parsed);
    }
    return parsed.parsedOk ? parsed.col : def;
}

void SetFileStatePath(FileState* fs, Str path);
void SetFileStatePath(FileState* fs, WStr path);

Themes* ParseThemes(Str);
void FreeParsedThemes(Themes*);

#define GetPrefsColor(name) GetParsedColor(name)
ParsedColor& CanvasBgColSetting(EngineBase* engine);

// the Manage Stamps dialog edits a copy of Settings > Stamps; both apps
// draw it, these are its lists and edits
struct ManageStampsItem {
    Str text;  // as in the settings: \n (backslash n) starts a new line
    Str color; // e.g. "#d40000", empty for the default
    Str key;   // keyboard shortcut, kept as is
};

struct ManageStampsModel {
    Vec<ManageStampsItem> items;
    int sel = -1;
    ~ManageStampsModel();
};

void ManageStampsInit(ManageStampsModel*);
bool ManageStampsAdd(ManageStampsModel*, Str text, Str color);
bool ManageStampsUpdate(ManageStampsModel*, Str text, Str color);
void ManageStampsRemove(ManageStampsModel*);
bool ManageStampsCanMove(ManageStampsModel*, int dir);
void ManageStampsMove(ManageStampsModel*, int dir);
void ManageStampsApply(ManageStampsModel*);
TempStr ManageStampsStateTemp(ManageStampsModel*);
