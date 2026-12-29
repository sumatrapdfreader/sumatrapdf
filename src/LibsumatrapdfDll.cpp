/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include <windows.h>

extern "C" void destroy_system_font_list(void);

// PdfPreview.dll and PdfFilter.dll can share this DLL in one process, so the
// font list goes away with it and not with either of them.
BOOL WINAPI DllMain(HINSTANCE /*hInstance*/, DWORD reason, LPVOID reserved) {
    // reserved is set when the process exits: leave the memory to the OS
    if (reason == DLL_PROCESS_DETACH && !reserved) {
        destroy_system_font_list();
    }
    return TRUE;
}
