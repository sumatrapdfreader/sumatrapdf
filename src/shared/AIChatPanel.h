/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

namespace gpui {
struct Ctx;
struct El;
} // namespace gpui

struct MainWindow;
struct AIChatProvider;

AIChatProvider* GetClaudeCodeProvider();

AIChatProvider* GetGrokBuildProvider();

AIChatProvider* GetCodexBuildProvider();

constexpr char kAntiGravityDefaultModel[] = "gemini-3.8-flash-medium";
AIChatProvider* GetAntiGravityProvider();

AIChatProvider* GetAIChatProvider(int providerId);
// implemented by each app
void AIChatModelsChanged(AIChatProvider* p);

void CreateAIChatPanel(MainWindow* win);
void DestroyAIChatPanel(MainWindow* win);
void DeleteAIChatWebViewDataDirs();
void ShutdownAIChatForMainWindow(MainWindow* win);

void OnAIChatToggle(MainWindow* win, int providerId);
// CmdToggleAIChat: closes the current tab's chat or opens one
void OnAIChatToggleCurrent(MainWindow* win);
void OnAIChatTabChanged(MainWindow* win);
void AIChatLanguageChanged(MainWindow* win);
void UpdateAIChatTheme(MainWindow* win);
void UpdateAIChatDpi(MainWindow* win, int dpi);
void RelayoutAIChatPanel(MainWindow* win);
void UpdateAIChatPanelRtl(MainWindow* win, bool rtl);

gpui::El* AIChatPanelBuild(MainWindow* win, gpui::Ctx* cx);
void AIChatTick(MainWindow* win, int elapsedMs);
int AIChatPanelDx(MainWindow* win);
TempStr AIChatPanelStateTemp(MainWindow* win);

void AIChatHistoryAddUser(MainWindow* win, Str text);
void AIChatHistoryAppendText(MainWindow* win, Str text);
void AIChatHistoryAddTool(MainWindow* win, Str text);
void AIChatHistoryFlushBlock(MainWindow* win);
