/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: settings round-trip. The settings file format is part of the port's
// contract (agents.md). cmd/gen-settings.ts generates the golden file in
// docs/test from orig's defaults. Account for ng's differences below.

#include "base/Base.h"
#include "base/File.h"
#include "base/SettingsUtil.h"

#include "Settings.h"
#include "AppSettings.h"

// must be last due to assert() over-write
#include "base/tests/UtAssert.h"

// in src/tools/test_util.cpp
TempStr TestDocPathTemp(Str relPath);

void AppSettingsTest() {
    TempStr path = TestDocPathTemp(StrL("docs/test/SumatraPDF-settings.txt"));
    Str golden = file::ReadFile(path);
    utassert(len(golden) > 0);
    AutoCall freeGolden((void (*)(Str))str::Free, golden);

    // ng maps Windows scrollbars to smart and adds its Linux UI scale
    // setting on every platform when serializing all fields.
    TempStr expectLoaded = str::ReplaceTemp(golden, StrL("Scrollbars = windows"), StrL("Scrollbars = smart"));
    expectLoaded = str::ReplaceTemp(expectLoaded, StrL("UIFontSize = "), StrL("UiScalePercent = 100\r\nUIFontSize = "));

    // the defaults serialize to the golden file, with those substitutions
    Settings* def = NewSettings({});
    utassert(def != nullptr);
    Str serialized = SerializeSettings(def, {}, SerializeOpt::All);
    utassert(str::Eq(serialized, expectLoaded));
    str::Free(serialized);
    DeleteSettings(def);

    // Loading orig's file keeps its explicit values for tabs and thumbnails.
    Settings* loaded = NewSettings(golden);
    utassert(loaded != nullptr);
    Str out = SerializeSettings(loaded, golden, SerializeOpt::All);
    utassert(str::Eq(out, expectLoaded));
    str::Free(out);
    DeleteSettings(loaded);

    // File history and restored tabs support the same five top panel views.
    for (Str view : {StrL("bookmarks"), StrL("thumbnails"), StrL("favorites"), StrL("signatures"), StrL("layers")}) {
        TempStr data =
            fmt("FileStates [\n [\n SidebarView = %s\n ]\n]\n"
                "SessionData [\n [\n TabStates [\n [\n SidebarView = %s\n ]\n ]\n ]\n]\n",
                view, view);
        loaded = NewSettings(data);
        utassert(len(*loaded->fileStates) == 1 && len(*loaded->sessionData) == 1);
        auto* tabs = (*loaded->sessionData)[0]->tabStates;
        utassert(len(*tabs) == 1);
        utassert(str::Eq((*loaded->fileStates)[0]->sidebarView, view));
        utassert(str::Eq((*tabs)[0]->sidebarView, view));
        DeleteSettings(loaded);
    }

    loaded = NewSettings(StrL("UiScalePercent = 150\n"));
    out = SerializeSettings(loaded, {}, SerializeOpt::All);
    DeleteSettings(loaded);
    loaded = NewSettings(out);
    utassert(loaded->uiScalePercent == 150);
    str::Free(out);
    DeleteSettings(loaded);

    // ng on Windows shares orig's settings file, and array elements don't keep
    // unknown keys: a save must not drop what orig wrote into a FileState
    Str withFile = StrL(
        "FileStates [\n"
        "\t[\n"
        "\t\tFilePath = C:\\doc.pdf\n"
        "\t\tPageNo = 3\n"
        "\t\tMeasurementScale = 2.5\n"
        "\t\tMeasurementUnit = mm\n"
        "\t]\n"
        "]\n");
    loaded = NewSettings(withFile);
    utassert(loaded != nullptr);
    out = SerializeSettings(loaded, withFile, SerializeOpt::All);
    utassert(str::Contains(out, StrL("MeasurementScale = 2.5")));
    utassert(str::Contains(out, StrL("MeasurementUnit = mm")));
    str::Free(out);
    DeleteSettings(loaded);
}
