/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/GuessFileType.h"

#include "gui/UIModels.h"

#include "base/SettingsUtil.h"
#include "Settings.h"
#include "AppSettings.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "Annotation.h"

// must be last to over-write assert()
#include "base/tests/UtAssert.h"

TempStr TestDocPathTemp(Str relPath);

// moving a bordered annotation must not grow its /Rect: the bounds include
// the border, so setting them as /Rect grew it on every move or nudge
static void SetRectMoveKeepsSize() {
    // creating an annotation reads the default author
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    TempStr path = TestDocPathTemp(StrL("docs/test/zlib.3.pdf"));
    EngineBase* engine = CreateEngineFromFile(path, nullptr, true);
    utassert(engine);
    if (!engine) {
        return;
    }
    AnnotCreateArgs args;
    args.annotType = AnnotationType::Square;
    args.borderWidth = 6;
    args.hasRect = true;
    args.rect = RectF(100, 100, 120, 60);
    Annotation* annot = EngineMupdfCreateAnnotation(engine, 1, PointF(100, 100), &args);
    utassert(annot);
    if (annot) {
        RectF rect = GetRect(annot);
        RectF bounds = GetBounds(annot);
        for (int i = 0; i < 10; i++) {
            RectF moved = GetBounds(annot);
            moved.x += 3;
            moved.y += 2;
            SetRect(annot, moved);
        }
        RectF rect2 = GetRect(annot);
        RectF bounds2 = GetBounds(annot);
        utassert(fabsf(rect2.dx - rect.dx) < 0.01f);
        utassert(fabsf(rect2.dy - rect.dy) < 0.01f);
        utassert(fabsf(bounds2.dx - bounds.dx) < 0.01f);
        utassert(fabsf(bounds2.dy - bounds.dy) < 0.01f);
        utassert(fabsf(rect2.x - rect.x - 30) < 0.01f);
        utassert(fabsf(rect2.y - rect.y - 20) < 0.01f);
    }
    SafeEngineRelease(&engine);
    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
}

static void CheckRect(RectF got, RectF want) {
    utassert(fabsf(got.x - want.x) < 0.01f);
    utassert(fabsf(got.y - want.y) < 0.01f);
    utassert(fabsf(got.dx - want.dx) < 0.01f);
    utassert(fabsf(got.dy - want.dy) < 0.01f);
}

// a free text annotation is upright in the view it was made in, and more text
// makes its box higher there (#5191)
static void FreeTextFollowsViewRotation() {
    Settings* prevSettings = gSettings;
    if (!gSettings) {
        gSettings = NewSettings({});
    }
    TempStr path = TestDocPathTemp(StrL("docs/test/zlib.3.pdf"));
    EngineBase* engine = CreateEngineFromFile(path, nullptr, true);
    utassert(engine);
    if (!engine) {
        return;
    }
    struct {
        int rotation;
        RectF rect;
        RectF grown;
    } tests[] = {
        {0, {300, 400, 80, 20}, {300, 400, 80, 50}},
        {90, {300, 320, 20, 80}, {300, 320, 50, 80}},
        {180, {220, 380, 80, 20}, {220, 350, 80, 50}},
        {270, {280, 400, 20, 80}, {250, 400, 50, 80}},
    };
    PointF pos(300, 400);
    for (auto& test : tests) {
        CheckRect(RectPlacedInView(pos, SizeF(80, 20), test.rotation), test.rect);
        CheckRect(RectPlacedInView(pos, SizeF(80, 20), test.rotation - 360), test.rect);
        AnnotCreateArgs args;
        args.annotType = AnnotationType::FreeText;
        args.viewRotation = test.rotation;
        args.hasRect = true;
        args.rect = test.rect;
        Annotation* annot = EngineMupdfCreateAnnotation(engine, 1, pos, &args);
        utassert(annot);
        if (!annot) {
            continue;
        }
        utassert(FreeTextViewRotation(annot) == test.rotation);
        CheckRect(GetRect(annot), test.rect);
        utassert(fabsf(FreeTextBoxSize(annot).dx - 80) < 0.01f);
        utassert(fabsf(FreeTextBoxSize(annot).dy - 20) < 0.01f);
        GrowFreeTextBox(annot, 10);
        CheckRect(GetRect(annot), test.rect);
        GrowFreeTextBox(annot, 50);
        CheckRect(GetRect(annot), test.grown);

        utassert(CopyAnnotation(annot));
        Annotation* pasted = PasteCopiedAnnotation(engine, 1, PointF(100, 100));
        utassert(pasted);
        utassert(FreeTextViewRotation(pasted) == test.rotation);
        CheckRect(GetRect(pasted), {100, 100, test.grown.dx, test.grown.dy});
    }
    FreeAnnotationClipboard();
    SafeEngineRelease(&engine);
    if (!prevSettings) {
        DeleteSettings(gSettings);
        gSettings = nullptr;
    }
}

void Annotation_UnitTests() {
    SetRectMoveKeepsSize();
    FreeTextFollowsViewRotation();
}
