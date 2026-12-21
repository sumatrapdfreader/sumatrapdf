/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/UITask.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "DisplayMode.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Theme.h"
#include "SumatraPDF.h"
#include "SvgIcons.h"
#include "Translations.h"
#include "EutlTrust.h"
#include "SignatureUICommon.h"

static const Color kColValid = MkRgb(0x1a, 0x7f, 0x37);
static const Color kColProblem = MkRgb(0xb5, 0x80, 0x00);
static const Color kColInvalid = MkRgb(0xc6, 0x28, 0x28);
static const Color kColBarProblemBg = MkRgb(0xff, 0xf3, 0xb0);
static const Color kColBarInvalidBg = MkRgb(0xff, 0xd6, 0xd6);
static const Color kColBarWarnText = MkRgb(0x20, 0x20, 0x20);

PdfSigResult* TabSignatures(WindowTab* tab) {
    return tab ? tab->signatures : nullptr;
}

PdfSigResult* CurrentSignatures(MainWindow* win) {
    return win ? TabSignatures(win->CurrentTab()) : nullptr;
}

DisplayModel* SignatureMarkModel(MainWindow* win) {
    return win->pdfAnnotationsToolbarEnabled ? nullptr : win->AsFixed();
}

Rect SignatureScreenRect(DisplayModel* dm, const PdfSigEntry* e) {
    if (e->rect.IsEmpty() || e->pageNo <= 0 || !dm->ValidPageNo(e->pageNo) || !dm->PageVisible(e->pageNo)) {
        return {};
    }
    return dm->CvtToScreen(e->pageNo, e->rect);
}

int SignatureAtPoint(MainWindow* win, Point pt) {
    PdfSigResult* res = CurrentSignatures(win);
    DisplayModel* dm = SignatureMarkModel(win);
    if (!res || !dm) {
        return -1;
    }
    for (int i = 0; i < len(res->entries); i++) {
        if (SignatureScreenRect(dm, res->entries[i]).Contains(pt)) {
            return i;
        }
    }
    return -1;
}

struct SigMarkClick {
    MainWindow* win = nullptr;
    int idx = 0;
};

static void OnSigMarkClick(SigMarkClick* c) {
    if (IsMainWindowValid(c->win)) {
        ShowSignatureDialog(c->win, c->idx);
    }
    delete c;
}

bool SigMarksOnLeftDown(MainWindow* win, int x, int y) {
    int idx = SignatureAtPoint(win, Point{x, y});
    if (idx < 0) {
        return false;
    }
    auto* c = new SigMarkClick{win, idx};
    uitask::Post(MkFunc0<SigMarkClick>(OnSigMarkClick, c), "SigMarkClick");
    return true;
}

bool TabHasSignatures(WindowTab* tab) {
    PdfSigResult* res = TabSignatures(tab);
    return res && len(res->entries) > 0;
}

SigVerdict OverallSigVerdict(const PdfSigSummary& sum) {
    if (sum.anyInvalid) {
        return SigVerdict::Invalid;
    }
    if (sum.anyUnknown) {
        return SigVerdict::Unknown;
    }
    return sum.nQualified > 0 ? SigVerdict::ValidQualified : SigVerdict::Valid;
}

Str OverallSigMessage(const PdfSigSummary& sum) {
    if (sum.anyInvalid) {
        return Tr("At least one signature is invalid.");
    }
    if (sum.anyUnknown) {
        return Tr("At least one signature has problems.");
    }
    if (sum.nQualified > 0) {
        return Tr("Signed with a qualified signature. All signatures are valid.");
    }
    return Tr("Signed and all signatures are valid.");
}

const char* SigVerdictIcon(SigVerdict v) {
    switch (v) {
        case SigVerdict::Invalid:
            return gIconSigInvalid;
        case SigVerdict::Unknown:
            return gIconSigProblem;
        default:
            return gIconSigValid;
    }
}

Color SigVerdictColor(SigVerdict v) {
    switch (v) {
        case SigVerdict::Invalid:
            return kColInvalid;
        case SigVerdict::Unknown:
            return kColProblem;
        default:
            return kColValid;
    }
}

// a bar with problems stands out; a valid one looks like the rest of the window
void SigBarColors(SigVerdict v, Color* bg, Color* txt) {
    *bg = ThemeControlBackgroundColor();
    *txt = ThemeWindowTextColor();
    if (ThemeIsWin11()) {
        // severity-tinted card fill with primary text color
        bool light = IsLightColor(*bg);
        if (v == SigVerdict::Invalid) {
            *bg = light ? MkRgb(0xfd, 0xe7, 0xe9) : MkRgb(0x44, 0x27, 0x26);
        } else if (v == SigVerdict::Unknown) {
            *bg = light ? MkRgb(0xff, 0xf4, 0xce) : MkRgb(0x43, 0x35, 0x19);
        } else {
            *bg = light ? MkRgb(0xdf, 0xf6, 0xdd) : MkRgb(0x39, 0x3d, 0x1b);
        }
        return;
    }
    if (v == SigVerdict::Unknown || v == SigVerdict::Invalid) {
        *bg = v == SigVerdict::Invalid ? kColBarInvalidBg : kColBarProblemBg;
        *txt = kColBarWarnText;
    }
}

bool SigBarWanted(MainWindow* win) {
    PdfSigResult* res = CurrentSignatures(win);
    if (!res || res->sum.nSigned == 0 || res->barDismissed || !gSettings->showSignatureStatus) {
        return false;
    }
    return !win->IsFullScreenOrPresentation();
}

void GoToSignature(MainWindow* win, const PdfSigEntry* e) {
    if (win->ctrl && e->pageNo > 0 && e->pageNo <= win->ctrl->PageCount()) {
        win->ctrl->GoToPage(e->pageNo, true);
    }
}

// EngineMupdf writes the signature report in English: it is also built in the
// previewer DLLs, which have no translations, and tests read it. These are its
// lines (without the leading spaces), translated here when shown.
static const Str kSigLineTemplates[] = {
    // fixed lines first, so "Signed by: (unknown)" doesn't match "Signed by: %s"
    TrN("Locks the document: no changes allowed after this signature"),
    TrN("Only permitted signature validation data, document timestamps or additional signatures were added after "
        "signing."),
    TrN("Only permitted signature validation data or document timestamps were added after signing."),
    TrN("Only permitted additional signatures were added after signing."),
    TrN("The document was changed since the signature was applied."),
    TrN("The document wasn't changed since the signature was applied."),
    TrN("Source of trust: European Union Trusted List (EUTL)"),
    TrN("Source of trust: Windows Certificate Store"),
    TrN("Source of trust: none"),
    TrN("The certificate says it is qualified, but the EU Trusted List isn't downloaded."),
    TrN("Revocation: the certificate was revoked."),
    TrN("Revocation: the certificate was revoked, but only after this signature was made."),
    TrN("Revocation: the certificate wasn't revoked."),
    TrN("Revocation: not checked, no revocation data is available."),
    TrN("This signature is LTV enabled."),
    TrN("This signature isn't LTV enabled."),
    TrN("not signed"),
    TrN("Timestamp certificate:"),
    TrN("User certificate:"),
    TrN("Signed by: (unknown)"),
    TrN("The time and date displayed is from the secure time & date server."),
    TrN("This timestamp couldn't be verified."),
    TrN("The time and date displayed is from the user device."),
    TrN("The signature was validated as of the secure (timestamp) time."),
    TrN("The signature was validated as of the current time."),
    TrN("The certificate isn't valid at that time, and no trusted timestamp proves the signature was made while it "
        "was."),
    TrN("Included Time Stamp:"),
    TrN("This timestamp couldn't be verified, so this time proves nothing."),
    TrN("The signed files couldn't be checked: their digest algorithm isn't supported."),
    TrN("The signer's certificate wasn't valid at the signature time."),
    TrN("The signer's certificate doesn't chain to a trusted root."),
    TrN("Integrity protection:"),
    // lines with values
    TrN("The certificate says it is qualified, but the EU Trusted List (last checked on %s) doesn't confirm it."),
    TrN("This is an advanced electronic signature with a qualified certificate, based on EU Trusted List information "
        "last checked on %s."),
    TrN("This is a Qualified Electronic Signature according to EU Regulation 910/2014, based on EU Trusted List "
        "information last checked on %s."),
    TrN("This is a Qualified Electronic Seal according to EU Regulation 910/2014, based on EU Trusted List information "
        "last checked on %s."),
    TrN("Status: %s"),
    TrN("This signature isn't LTV enabled and expires after: %s"),
    TrN("Signature level: %s"),
    TrN("Signature %d (document timestamp):"),
    TrN("Signature %d (page %d):"),
    TrN("Signature %d:"),
    TrN("Signed by: %s"),
    TrN("Signature time: %s"),
    TrN("Certificate issued by: %s"),
    TrN("Certificate valid from %s to %s"),
    TrN("Hash algorithm: %s"),
    TrN("Signature algorithm: %s"),
    TrN("Document hash: %s"),
    TrN("Policy ID: %s"),
    TrN("Seal: %s"),
    TrN("Format: %s"),
    TrN("reason: %s"),
    TrN("location: %s"),
    TrN("contact: %s"),
    TrN("%d files aren't covered by the protection, e.g. %s."),
    TrN("The signature couldn't be checked: %s."),
    TrN("The package has the files it had when it was protected (%d files)."),
    TrN("The document wasn't changed after it was signed (%d files checked)."),
    TrN("The signer's certificate chains to the trusted root %s."),
    TrN("%s was changed or removed after signing."),
    TrN("%s is missing."),
    TrN("Certified: %s"),
    TrN("%d later signature(s) were added; the bytes this signature covers are intact."),
};

// values EngineMupdf puts in a line of the report: listed only so they get
// translated, TranslateSigLineTemp() translates them with GetTranslation()
__unused static const Str kSigLineValues[] = {
    TrN("no changes allowed"),
    TrN("form filling and signing allowed"),
    TrN("form filling, signing and annotations allowed"),
};

// splits tmpl at its %s / %d; true if line has that shape, the values in args
static bool MatchSigTemplate(Str tmpl, Str line, StrVec& args) {
    StrVec parts;
    int start = 0;
    for (int i = 0; i + 1 < len(tmpl); i++) {
        if (tmpl.s[i] == '%' && (tmpl.s[i + 1] == 's' || tmpl.s[i + 1] == 'd')) {
            parts.Append(Str(tmpl.s + start, i - start));
            start = i + 2;
            i++;
        }
    }
    parts.Append(Str(tmpl.s + start, len(tmpl) - start));
    int nParts = len(parts);
    if (nParts == 1) {
        return str::Eq(line, tmpl);
    }
    Str first = parts.At(0);
    Str last = parts.At(nParts - 1);
    // str::StartsWith/EndsWith are false for an empty prefix/suffix
    bool firstOk = len(first) == 0 || str::StartsWith(line, first);
    bool lastOk = len(last) == 0 || str::EndsWith(line, last);
    if (!firstOk || !lastOk || len(line) < len(first) + len(last)) {
        return false;
    }
    int pos = len(first);
    int end = len(line) - len(last);
    for (int i = 1; i < nParts; i++) {
        int valEnd = end;
        if (i < nParts - 1) {
            Str sep = parts.At(i);
            Str rest = Str(line.s + pos, end - pos);
            int idx = str::IndexOf(rest, sep);
            if (len(sep) == 0 || idx < 0) {
                return false;
            }
            valEnd = pos + idx;
            args.Append(Str(line.s + pos, valEnd - pos));
            pos = valEnd + len(sep);
        } else {
            args.Append(Str(line.s + pos, valEnd - pos));
        }
    }
    return true;
}

// one line of EngineMupdf's signature report, in the UI language
static TempStr TranslateSigLineTemp(Str line) {
    StrVec args;
    for (Str tmpl : kSigLineTemplates) {
        args.Reset();
        if (!MatchSigTemplate(tmpl, line, args)) {
            continue;
        }
        Str tr = trans::GetTranslation(tmpl);
        // the status is itself one of EngineMupdf's sentences
        bool isStatus = str::Eq(tmpl, StrL("Status: %s")) || str::Eq(tmpl, StrL("Certified: %s"));
        str::Builder out;
        int argNo = 0;
        for (int i = 0; i < len(tr); i++) {
            if (tr.s[i] == '%' && i + 1 < len(tr) && (tr.s[i + 1] == 's' || tr.s[i + 1] == 'd') && argNo < len(args)) {
                Str arg = args.At(argNo++);
                out.Append(isStatus ? trans::GetTranslation(arg) : arg);
                i++;
                continue;
            }
            out.AppendChar(tr.s[i]);
        }
        return ToStrTemp(out);
    }
    return str::DupTemp(line);
}

Str SigStatusForDisplay(Str status) {
    return trans::GetTranslation(status);
}

// the lines of `all` that aren't in `validity`, without the signature's header
static void AppendSignerInfo(str::Builder& out, Str all, Str validity, Str nl) {
    StrVec lines;
    Split(&lines, all, StrL("\n"), true);
    for (int i = 1; i < len(lines); i++) {
        Str line = lines[i];
        if (str::StartsWith(line, StrL("  Status:")) || str::Contains(validity, line)) {
            continue;
        }
        str::TrimWsBoth(line);
        if (str::EndsWith(line, StrL(":"))) {
            continue;
        }
        out.Append(TranslateSigLineTemp(line));
        out.Append(nl);
    }
}

static void AppendLines(str::Builder& out, Str text, Str nl) {
    StrVec lines;
    Split(&lines, text, StrL("\n"), true);
    for (Str line : lines) {
        str::TrimWsBoth(line);
        out.Append(TranslateSigLineTemp(line));
        out.Append(nl);
    }
}

// the Signature Properties dialog's text; nl ends each line
TempStr SignatureDialogTextTemp(const PdfSigEntry* e, Str nl) {
    str::Builder text;
    text.Append(Tr("Validity Summary"));
    text.Append(nl);
    AppendLines(text, e->validity, nl);
    text.Append(nl);
    text.Append(Tr("Signer Info"));
    text.Append(nl);
    AppendSignerInfo(text, e->details, e->validity, nl);
    return ToStrTemp(text);
}

#if OS_WIN
struct SigStatusJob {
    WindowTab* tab = nullptr;
    EngineBase* engine = nullptr;
    // only PDF signatures are checked against the EU trusted list
    bool needsEutl = false;
    // OfdTrustedCertificates, copied: the check runs on a thread
    StrVec trustedCerts;
    PdfSigResult* res = nullptr;
};

static void OnSigStatusDone(SigStatusJob* job) {
    WindowTab* tab = job->tab;
    EngineBase* engine = job->engine;
    PdfSigResult* res = job->res;
    delete job;
    defer {
        engine->Release();
    };
    if (!IsWindowTabValid(tab) || !tab->AsFixed() || tab->AsFixed()->GetEngine() != engine) {
        delete res;
        return;
    }
    // a reload: the bar stays closed if it was
    if (tab->signatures) {
        res->barDismissed = tab->signatures->barDismissed;
    }
    delete tab->signatures;
    tab->signatures = res;

    MainWindow* win = tab->win;
    if (IsCurrentTab(win, tab)) {
        OnTabSignaturesChecked(win);
    }
}

static void SigStatusThread(SigStatusJob* job) {
    if (job->needsEutl && EutlNeedsUpdate()) {
        EutlUpdate(nullptr);
    }
    Vec<Str> trusted;
    for (int i = 0; i < len(job->trustedCerts); i++) {
        VecAppend(trusted, job->trustedCerts.At(i));
    }
    job->res = EngineMupdfCheckSignatures(job->engine, &trusted);
    uitask::Post(MkFunc0<SigStatusJob>(OnSigStatusDone, job), "SigStatusDone");
}
#endif

// checks a signed document's signatures, for the bar, the sidebar view and the
// marks. On a thread: it hashes the file and may update the EU list.
void CheckTabSignatures(WindowTab* tab) {
#if OS_WIN
    if (gPluginMode || !tab || !tab->AsFixed()) {
        return;
    }
    EngineBase* engine = tab->AsFixed()->GetEngine();
    bool isPdf = EngineMupdfIsPdf(engine);
    bool hasSignatures = isPdf ? EngineMupdfCountSignedSignatures(engine) > 0 : EngineMupdfHasOfdSignatures(engine);
    if (!hasSignatures) {
        delete tab->signatures;
        tab->signatures = nullptr;
        return;
    }
    EutlRegisterLookup();
    auto* job = new SigStatusJob;
    job->tab = tab;
    job->engine = engine;
    job->needsEutl = isPdf;
    if (gSettings->ofdTrustedCertificates) {
        for (Str path : *gSettings->ofdTrustedCertificates) {
            job->trustedCerts.Append(path);
        }
    }
    engine->AddRef();
    RunAsync(MkFunc0<SigStatusJob>(SigStatusThread, job), StrL("SigStatus"));
#else
    (void)tab;
#endif
}
