/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;
struct DisplayModel;
struct CustomCommand;

// MouseMode setting, in its order
enum class MouseMode {
    Default,
    Select,
    Hand,
    Zoom,
};

enum class PageCursor {
    Arrow,
    Text,
    OpenHand,
    Zoom,
};

bool ShowDragHand(MainWindow* win);
PageCursor GetPageCursor(DisplayModel* dm, Point pt, int pageNo);
MouseMode GetMouseMode();
void SetMouseMode(MouseMode mode);
void CreateMouseModeCommands();
int MouseModeCmdId(MouseMode mode);
void RunSetMouseModeCmd(MainWindow* win, CustomCommand* cmd);
void ZoomToScreenRect(MainWindow* win, Rect screenRect);
void ZoomStepAtPoint(MainWindow* win, Point pt, bool zoomOut);
