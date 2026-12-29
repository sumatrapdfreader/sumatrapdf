/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// --- shared by AnnotFilterToolbarCommon.cpp and each app's AnnotFilterToolbar.cpp ---

// what orig's and ng's annotation filter have in common
struct AnnotFilterToolbarBase {
    MainWindow* win = nullptr;
    // all annotations of the document, and those the filter lets through
    Vec<Annotation*> annotations;
    Vec<Annotation*> visibleAnnots;
};

// implemented by each app
void ShowAnnotFilterWindow(MainWindow* win);
void HideAnnotFilterWindow(MainWindow* win);
void ResetAnnotFilterList(MainWindow* win);

WindowTab* FilterTab(AnnotFilterToolbarBase* f);
void LoadAnnotations(AnnotFilterToolbarBase* f);
Annotation* VisibleAnnotAt(AnnotFilterToolbarBase* f, int idx);
TempStr AnnotFilterFollowStateTemp(AnnotFilterToolbarBase* f, int topRow);

// the context menu of a row in the list
enum class AnnotListMenu {
    CopyComment = 1,
    Edit,
    Delete,
    Unreviewed,
    Accepted,
    Rejected,
    Completed,
    Cancelled,
};
bool RunReviewMenu(WindowTab*, Annotation*, AnnotListMenu);

struct AnnotListMenuItem {
    AnnotListMenu id = AnnotListMenu::CopyComment;
    Str title; // temp
    bool disabled = false;
};

void AnnotListMenuItems(Annotation* annot, int nSel, Vec<AnnotListMenuItem>& out);
void EditAnnotationFromList(WindowTab* tab, Annotation* annot);
TempStr AnnotSaveLabelTemp(WindowTab* tab);

constexpr int kSelectionDebounceMs = 300;

constexpr int kMaxListLines = 12;

constexpr int kFloatWinPadding = 8;

constexpr int kFloatWinGap = 6;

// the note preview under the list, and where the "?" sends for the filter syntax
constexpr int kAnnotNotePreviewLines = 6;
constexpr char kAnnotSearchSyntaxDocUri[] = "/Editing-annotations#search-syntax";
