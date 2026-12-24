/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;
struct DisplayModel;

constexpr char kConfigureViewDocUri[] = "/Viewing-modes#show-more-pages-side-by-side";
constexpr int kConfigureViewDx = 476;
constexpr float kViewZoomLevels[] = {kZoomFitWidth, kZoomFitPage, kZoomFitHeight, kZoomFitContent, kZoomActualSize};
constexpr int kColumnBoxGap = 6;
constexpr int kColumnBoxDy = 48;

// Automatic mode remembers the fixed selection underneath.
struct ConfigureViewState {
    int columns = 1;
    bool continuous = false;
    bool automatic = false;
    bool step = false;
    bool book = false;
    bool manga = false;

    bool operator==(const ConfigureViewState&) const = default;
    bool Load(MainWindow* win);
    void Apply(MainWindow* win) const;

    void Choose(int n) {
        columns = n;
        automatic = false;
        book = false;
    }

    void SetBook(bool enabled) {
        if (enabled) {
            Choose(2);
        }
        book = enabled;
    }

    void SetAutomatic(bool enabled) {
        automatic = enabled;
        if (enabled) {
            book = false;
        }
    }

    bool CanStep() const { return !continuous && (automatic || columns > 1); }

    bool Highlight(int n) const { return !automatic && n <= columns; }
};

struct ConfigureViewPreview {
    ConfigureViewState initial;
    DisplayModel* model = nullptr;
    float initialZoom = 0;
    float zoom = 0;
    ScrollState restoreScroll;
    int restoreStartPage = 0;
    int restoreAnchor = 0;
    // the tab's layout from before a fit button was checked
    float prevZoomVirtual = 0;
    DisplayMode prevDisplayMode{};
    int prevColumns = 0;
    bool prevAutomaticColumns = false;
    bool changed = false;

    bool Begin(MainWindow* win, ConfigureViewState& draft);
    void Update(MainWindow* win, const ConfigureViewState& draft);
    void SetZoom(MainWindow* win, float level);
    void Accept() { changed = false; }
    void Cancel(MainWindow* win);
};

DisplayMode LayoutDisplayMode(int columns, bool book, bool continuous);
void KeepZoomForAutomaticColumns(MainWindow* win);
