/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;
struct CustomCommand;

// MouseMode setting, in its order
enum class MouseMode {
    Default,
    Select,
    Hand,
    Zoom,
};

MouseMode GetMouseMode();
void SetMouseMode(MouseMode mode);
void CreateMouseModeCommands();
int MouseModeCmdId(MouseMode mode);
void RunSetMouseModeCmd(MainWindow* win, CustomCommand* cmd);
void ZoomToScreenRect(MainWindow* win, Rect screenRect);
void ZoomStepAtPoint(MainWindow* win, Point pt, bool zoomOut);
