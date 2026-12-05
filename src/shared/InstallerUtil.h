/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// --- shared by InstallerUtil_win.cpp and each app's Installer.cpp, InstallerCommon.cpp, Uninstaller.cpp ---

constexpr DWORD kTenSecondsInMs = 10 * 1000;
bool IsProcWithModule(DWORD processId, Str modulePath);
bool KillProcWithId(DWORD processId, bool waitUntilTerminated);
bool KillProcWithIdAndModule(DWORD processId, Str modulePath, bool waitUntilTerminated);
Str ReadableProcName(Str procPath);
extern PreviousInstallationInfo gPrevInstall;
extern Flags gCliNew;
bool HasPreviousInstall();
void ClearReadOnly(Str path);
bool IsDiskFullError(DWORD err);
void CopySettingsFile(Flags* cli);
bool CanConvertPortable();
void DeletePortableAfterInstall(Flags* cli);
void CreateAppShortcuts(bool forAllUsers, bool withDesktop, Str installedExePath);
void AddInstallDirToPath(bool allUsers, Str installDir);
TempStr GetInstalledExePathTemp(Flags* cli);
void StartSumatra();
TempStr GetDefaultInstallationDirTemp(bool forAllUsers, bool ignorePrev);
TempStr InstallDirForAllUsersTemp(Str current, bool forAllUsers);
void RelaunchMaybeElevatedFromTempDirectory(Flags* cli);
void InitSelfDelete();
void RemoveInstallDirFromPath(bool allUsers, Str installDir);
TempStr GetInstalledExePathTemp();
Str GetEnvRegKey(bool allUsers);
bool CopySelfToDir(Str destDir);
bool KillProcessesUsingInstallation();

// implemented by each app
bool KillProcWithIdAndModule(DWORD processId, Str modulePath, bool waitUntilTerminated);
bool KillProcessesUsingInstallationDir(Str dir);
bool IsProcessUsingFiles(DWORD procId, Str file1, Str file2);
void GetPrevInstallShellExt(PreviousInstallationInfo* info);
void InstallerRepaintNow();
bool InstallerAllUsersChecked();
TempStr InstallerShellExtArgsTemp(Flags* cli);
void ProcessesUsingInstallation(StrVec& names);

// --- shared by InstallerUtil_win.cpp and each app's Installer.cpp ---

int RestartElevatedForAllUsers(Flags* cli);

// --- shared by InstallerUtil_win.cpp and each app's Uninstaller.cpp ---

void RemoveInstalledFiles();
bool IsRevealingLettersAnimRunning();
void RevealingLettersAnim();

constexpr int kInstallerWinMargin = 8;

// how long the animation lasts, in seconds
constexpr double kRevealingAnimDur = 2;
