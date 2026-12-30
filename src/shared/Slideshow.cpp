/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#if defined(SUMATRA_NG)
#include "VirtKeys.h"
#else
#include "base/Win.h"
#endif
#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "Commands.h"
#include "Translations.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "MainWindow.h"
#include "SumatraPDF.h"
#include "ReadingAutoScroll.h"

static constexpr int kMaxSlideSeconds = 60;

void SlideshowIntervals(StrVec& items) {
    for (int i = 1; i <= kMaxSlideSeconds; i++) {
        items.Append(fmt("%d", i));
    }
}

void SlideshowCorners(StrVec& items) {
    items.Append(Tr("Off"));
    items.Append(Tr("Top left"));
    items.Append(Tr("Top right"));
    items.Append(Tr("Bottom left"));
    items.Append(Tr("Bottom right"));
}

static bool CanStartSlideshow(MainWindow* win) {
    return IsMainWindowValidAndNotClosing(win) && win->AsFixed() && !gPluginMode &&
           HasPermission(Perm::FullscreenAccess);
}

void StartSlideshowCommand(MainWindow* win, CustomCommand* cmd) {
    if (!CanStartSlideshow(win)) {
        return;
    }
    if (!cmd || !cmd->firstArg) {
        ShowSlideshowDialog(win);
        return;
    }
    SlideshowOptions opts;
    opts.seconds = GetCommandIntArg(cmd, StrL("seconds"), opts.seconds);
    opts.reverse = GetCommandBoolArg(cmd, StrL("reverse"), false);
    opts.repeat = GetCommandBoolArg(cmd, StrL("repeat"), false);
    opts.corner = GetCommandIntArg(cmd, StrL("corner"), 0);
    StartSlideshow(win, opts);
}

static void ResetSlide(MainWindow* win, u64 now) {
    auto& s = win->slideshow;
    s.page = win->ctrl->CurrentPageNo();
    s.remainingMs = s.options.seconds * 1000;
    s.deadline = now + s.remainingMs;
    if (s.options.corner) {
        ScheduleRepaint(win, 0);
    }
}

void StartSlideshow(MainWindow* win, SlideshowOptions opts) {
    if (!CanStartSlideshow(win)) {
        return;
    }
    ReadingAutoScrollStop(win);
    StopSlideshow(win);
    if (!win->InPresentation()) {
        ToggleFullScreen(win, true);
    }
    if (!win->InPresentation()) {
        return;
    }
    if (win->InBlankPresentation()) {
        win->ChangePresentationMode(WindowMode::Presentation);
    }
    auto& s = win->slideshow;
    opts.seconds = limitValue(opts.seconds, 1, kMaxSlideSeconds);
    opts.corner = limitValue(opts.corner, 0, 4);
    s.options = opts;
    s.document = win->ctrl;
    s.paused = s.suspended = false;
    ResetSlide(win, GetTickCount64());
#if !defined(SUMATRA_NG)
    SetTimer(win->hwndCanvas, kSlideshowTimerID, 100, nullptr);
#endif
}

void StopSlideshow(MainWindow* win) {
    auto& s = win->slideshow;
    if (!s.document) {
        return;
    }
    s.document = nullptr;
#if !defined(SUMATRA_NG)
    KillTimer(win->hwndCanvas, kSlideshowTimerID);
#endif
    if (s.options.corner) {
        ScheduleRepaint(win, 0);
    }
}

static int SecondsLeft(const SlideshowState& s) {
    return (s.remainingMs + 999) / 1000;
}

void SlideshowTick(MainWindow* win) {
    auto& s = win->slideshow;
    if (!s.document) {
        return;
    }
    if (win->ctrl != s.document || !win->InPresentation()) {
        StopSlideshow(win);
        return;
    }
    u64 now = GetTickCount64();
    if (s.page != win->ctrl->CurrentPageNo()) {
        ResetSlide(win, now);
    }
    if (win->InBlankPresentation() || s.paused) {
        s.suspended = true;
        return;
    }
    if (s.suspended) {
        s.deadline = now + s.remainingMs;
        s.suspended = false;
    }
    if (now < s.deadline) {
        int prev = SecondsLeft(s);
        s.remainingMs = (int)(s.deadline - now);
        if (s.options.corner && prev != SecondsLeft(s)) {
            ScheduleRepaint(win, 0);
        }
        return;
    }

    // Stay in this document and leave the final slide up until the user exits.
    bool reverse = s.options.reverse;
    bool moved = reverse ? win->ctrl->GoToPrevPage() : win->ctrl->GoToNextPage();
    if (!moved) {
        if (!s.options.repeat) {
            StopSlideshow(win);
            return;
        }
        win->ctrl->GoToPage(reverse ? win->ctrl->PageCount() : 1, false);
    }
    ResetSlide(win, GetTickCount64());
}

bool SlideshowOnKey(MainWindow* win, int key, bool held) {
    auto& s = win->slideshow;
    if (!s.document || s.document != win->ctrl || !win->InPresentation()) {
        return false;
    }
    if (key == VK_ESCAPE) {
        ExitFullScreen(win);
        return true;
    }
    if (win->InBlankPresentation()) {
        return false;
    }
    switch (key) {
        case VK_SPACE:
            if (held) {
                return true;
            }
            s.paused = !s.paused;
            s.suspended = true;
            SlideshowTick(win);
            ScheduleRepaint(win, 0);
            return true;
        case VK_LEFT:
        case VK_UP:
        case VK_PRIOR:
            win->ctrl->GoToPrevPage();
            break;
        case VK_RIGHT:
        case VK_DOWN:
        case VK_NEXT:
            win->ctrl->GoToNextPage();
            break;
        default:
            return false;
    }
    ResetSlide(win, GetTickCount64());
    return true;
}

TempStr SlideshowProgressTemp(MainWindow* win) {
    auto& s = win->slideshow;
    if (!s.document || s.document != win->ctrl || !s.options.corner || win->InBlankPresentation()) {
        return {};
    }
    int page = win->ctrl->CurrentPageNo();
    int count = win->ctrl->PageCount();
    TempStr left = fmt(Tr("%d remaining").s, s.options.reverse ? page - 1 : count - page);
    Str time = s.paused ? Tr("Paused") : fmt(Tr("%d s").s, SecondsLeft(s));
    return fmt("%d / %d    %s    %s", page, count, left, time);
}

Rect SlideshowProgressRect(MainWindow* win, Size viewport, Size text, int padding) {
    int corner = win->slideshow.options.corner;
    int dx = std::min(viewport.dx, text.dx + padding * 2);
    int dy = std::min(viewport.dy, text.dy + padding);
    int x = corner == 2 || corner == 4 ? viewport.dx - dx - padding : padding;
    int y = corner >= 3 ? viewport.dy - dy - padding : padding;
    return Rect(limitValue(x, 0, viewport.dx - dx), limitValue(y, 0, viewport.dy - dy), dx, dy);
}
