/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;
struct FileSearchJob;

struct FileSearchHit {
    Str path; // only the heading stores the file path
    Str label;
    int page = 0; // 0 for the file heading
    int start = 0;
    int end = 0;
    int boldStart = 0; // byte range within label
    int boldLen = 0;
};

struct FileSearch {
    Vec<FileSearchHit> rows;
    Str status;
    Func0 updated;
    FileSearchJob* job = nullptr;

    ~FileSearch();
    void Start(Str query, Str folder, bool tabs, bool recursive, bool regex, bool matchCase);
    void Stop();
    void Open(MainWindow* win, int index);
    void SetStatus(Str text);
};

TempStr FileSearchFolderTemp(MainWindow* win);
void ShowFindInFiles(MainWindow* win);
FileSearch* FileSearchForTest(MainWindow** owner);
