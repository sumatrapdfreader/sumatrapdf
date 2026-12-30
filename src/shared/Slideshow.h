/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct CustomCommand;
struct DocController;
struct MainWindow;

struct SlideshowOptions {
    int seconds = 5;
    bool reverse = false;
    bool repeat = false;
    int corner = 0; // off, top left, top right, bottom left, bottom right
};

struct SlideshowState {
    SlideshowOptions options;
    DocController* document = nullptr; // identity only
    int page = 0;
    u64 deadline = 0;
    int remainingMs = 0;
    bool paused = false;
    bool suspended = false;
};

void SlideshowIntervals(StrVec& items);
void SlideshowCorners(StrVec& items);
void ShowSlideshowDialog(MainWindow*);
void StartSlideshow(MainWindow*, SlideshowOptions);
void StartSlideshowCommand(MainWindow*, CustomCommand*);
void StopSlideshow(MainWindow*);
void SlideshowTick(MainWindow*);
bool SlideshowOnKey(MainWindow*, int key, bool held);
TempStr SlideshowProgressTemp(MainWindow*);
Rect SlideshowProgressRect(MainWindow*, Size viewport, Size text, int padding);

constexpr int kSlideshowTimerID = 24;
