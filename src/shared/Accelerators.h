/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "ShortcutParse.h"

struct MainWindow;

enum class MarkupSelection {
    None,
    Rectangle,
    Text,
    Count
};

struct Accel {
    KeyShortcut sc;
    int cmd;
    MarkupSelection markup = MarkupSelection::None;
    int fallbackCmd = 0;
};

struct AccelStroke {
    Str stroke;
    int cmd;
    MarkupSelection markup;
};

MarkupSelection GetMarkupSelection(MainWindow*);
int ResolveMarkupShortcut(int cmd, MarkupSelection);
void FreeAcceleratorTables();
void CreateSumatraAcceleratorTable();
const Accel* GetAcceleratorTable(int& nOut);
const AccelStroke* GetAcceleratorStrokes(int& nOut);
TempStr AppendAccelKeyToMenuStringTemp(TempStr str, int cmdId);
TempStr ShortcutsForCmdTemp(int cmdId, int maxCount);
int SafeAcceleratorCmd(u16 vk, bool ctrl, bool shift, bool alt, bool cmd = false,
                       MarkupSelection selection = MarkupSelection::None);
int AcceleratorCmd(u16 vk, bool ctrl, bool shift, bool alt, bool cmd = false);
int AsciiAcceleratorCmd(u32 ch, MarkupSelection);
void AcceleratorsOnKeyDown(int vk);
bool IsKeypadMultiplyChar(u32 ch);
bool IsSafeAccel(const Accel&);
bool IsSafeTreeAccel(const Accel&);

#if OS_WIN
HACCEL* GetAcceleratorTables(MarkupSelection);
#endif

#if OS_WASM
bool IsBrowserReservedShortcut(const KeyShortcut&);
int WasmAcceleratorCmd(u16 vk, u32 ch, bool ctrl, bool shift, bool alt, MarkupSelection);
#endif
