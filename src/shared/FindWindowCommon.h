/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// --- constants shared by orig's and ng's FindWindow.cpp and FindBar.cpp ---

constexpr int kFindWinPadding = 8;

constexpr int kFindWinGap = 6;

// command ids for the bar's and the window's toolbar buttons; must not collide
constexpr int kFindBarCloseCmdId = (int)CmdLast + 50;
constexpr int kFindWinPinCmdId = (int)CmdLast + 51;
constexpr int kFindBarPinCmdId = (int)CmdLast + 52;
constexpr int kFindWinCloseCmdId = (int)CmdLast + 53;

// Keep a checked option distinct from hover even on low-contrast themes.
#if defined(SUMATRA_NG)
inline gp::El* FindButtonEl(gp::Ctx* cx, gpc::Button* button, bool checked) {
    auto* el = button->Selected(checked)->IntoEl();
    return checked ? el->Border(1, gp::ThemeNow(cx->app).foreground) : el;
}
#else
struct FindIconButton : VirtIconButton {
    void Paint(VirtPaintCtx& ctx) override {
        VirtIconButton::Paint(ctx);
        if (isSelected && IsEnabled()) {
            ctx.gfx->DrawRect(ctx.bounds, ThemeWindowTextColor());
        }
    }
};
#endif
