/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Digitally signing a PDF with a PKCS#7 certificate. Kept out of
// EngineMupdf.cpp because PdfFilter / PdfPreview compile that file too and
// import mupdf through libsumatrapdf.def; signing is an app-only feature and
// dragging pdf_sign_signature & co. into those shell extensions would mean
// exporting them for no one.

#include "base/Base.h"
#include "base/File.h"
#include "base/ScopedWin.h"

// ng: Windows signs through wincrypt; Linux uses MuPDF's OpenSSL helper.
#if OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <wincrypt.h>
#endif

extern "C" {
#include <mupdf/pdf.h>
#if OS_WIN
#include "mupdf/pkcs7-windows.h"
#elif OS_DARWIN
#include "mupdf/pkcs7_mac.h"
#elif defined(SUMATRA_HAVE_OPENSSL)
#include "mupdf/helpers/pkcs7-openssl.h"
#endif
}

#include "gui/UIModels.h"

#include "Annotation.h"
#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "EngineMupdf.h"
#include "ImageReader.h"

#if OS_WIN
static TempStr SignerSha256Temp(pdf_pkcs7_signer* signer) {
    u8 hash[32];
    if (!pkcs7_windows_signer_sha256(signer, hash)) {
        return {};
    }
    return str::MemToHexTemp(Str((char*)hash, sizeofi(hash)));
}

TempStr SigningCertificateSha256Temp(Str path, Str password) {
    auto* ctx = fz_new_context_windows(kFzStoreUnlimited);
    if (!ctx) {
        return {};
    }
    pdf_pkcs7_signer* signer = nullptr;
    fz_var(signer);
    fz_try(ctx) {
        signer = pkcs7_windows_read_pfx(ctx, CStrTemp(path), CStrTemp(password));
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    TempStr result = SignerSha256Temp(signer);
    pdf_drop_signer(ctx, signer);
    fz_drop_context_windows(ctx);
    return result;
}
#endif

// True when this widget is a signature field the document's author left for
// someone to sign, i.e. a signature field with no signature in it yet. Its
// field name (which may legitimately be empty) goes to fieldNameOut, so the
// Sign Document dialog can preselect that field (issue #5964).
bool IsUnsignedSignatureWidget(Annotation* widget, TempStr* fieldNameOut) {
    if (!AnnotationIsLive(widget) || widget->type != AnnotationType::Widget) {
        return false;
    }
    EngineMupdf* e = widget->engine;
    pdf_annot* a = widget->pdfannot;
    if (!e || !a) {
        return false;
    }
    fz_context* ctx = e->Ctx();
    ScopedRecursiveMutex scope(&e->docLock);
    bool res = false;
    fz_try(ctx) {
        if (pdf_widget_type(ctx, a) == PDF_WIDGET_TYPE_SIGNATURE && !pdf_widget_is_signed(ctx, a)) {
            res = true;
            if (fieldNameOut) {
                char* name = pdf_load_field_name(ctx, pdf_annot_obj(ctx, a));
                *fieldNameOut = name ? str::DupTemp(Str(name)) : StrL("");
                fz_free(ctx, name);
            }
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        res = false;
    }
    return res;
}

// Names of the signature fields that are present but not signed yet, plus the
// 1-based page each sits on. A PDF prepared for signing has such a field, and
// signing it (rather than adding another) is what the author intended.
void EngineMupdfGetUnsignedSignatureFields(EngineBase* engine, StrVec& names, Vec<int>& pageNos) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf || !epdf->pdfdoc) {
        return;
    }
    ScopedRecursiveMutex scope(&epdf->docLock);
    fz_context* ctx = epdf->BaseCtx(scope);

    // finding the widgets means loading every page, which is O(pages). The
    // form's field tree says up front whether any signature field exists, so
    // documents without one (most of them) don't pay for it.
    int nSigFields = 0;
    fz_try(ctx) {
        nSigFields = pdf_count_signatures(ctx, epdf->pdfdoc);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return;
    }
    if (nSigFields == 0) {
        return;
    }

    pdf_page* page = nullptr;
    fz_var(page);
    fz_try(ctx) {
        int nPages = pdf_count_pages(ctx, epdf->pdfdoc);
        for (int pageIdx = 0; pageIdx < nPages; pageIdx++) {
            page = pdf_load_page(ctx, epdf->pdfdoc, pageIdx);
            for (pdf_annot* w = pdf_first_widget(ctx, page); w; w = pdf_next_widget(ctx, w)) {
                if (pdf_widget_type(ctx, w) != PDF_WIDGET_TYPE_SIGNATURE) {
                    continue;
                }
                if (pdf_widget_is_signed(ctx, w)) {
                    continue;
                }
                char* name = pdf_load_field_name(ctx, pdf_annot_obj(ctx, w));
                names.Append(name ? Str(name) : StrL(""));
                VecAppend(pageNos, pageIdx + 1);
                fz_free(ctx, name);
            }
            fz_drop_page(ctx, (fz_page*)page);
            page = nullptr;
        }
    }
    fz_always(ctx) {
        fz_drop_page(ctx, (fz_page*)page);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
}

// signatures already applied; a certifying signature has to be the first one
int EngineMupdfCountSignedSignatures(EngineBase* engine) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf || !epdf->pdfdoc) {
        return 0;
    }
    ScopedRecursiveMutex scope(&epdf->docLock);
    fz_context* ctx = epdf->BaseCtx(scope);
    int n = 0;
    pdf_page* page = nullptr;
    fz_var(page);
    fz_var(n);
    fz_try(ctx) {
        if (pdf_count_signatures(ctx, epdf->pdfdoc) == 0) {
            fz_throw(ctx, FZ_ERROR_ABORT, "no signature fields");
        }
        int nPages = pdf_count_pages(ctx, epdf->pdfdoc);
        for (int pageIdx = 0; pageIdx < nPages; pageIdx++) {
            page = pdf_load_page(ctx, epdf->pdfdoc, pageIdx);
            for (pdf_annot* w = pdf_first_widget(ctx, page); w; w = pdf_next_widget(ctx, w)) {
                if (pdf_widget_type(ctx, w) == PDF_WIDGET_TYPE_SIGNATURE && pdf_widget_is_signed(ctx, w)) {
                    n++;
                }
            }
            fz_drop_page(ctx, (fz_page*)page);
            page = nullptr;
        }
    }
    fz_always(ctx) {
        fz_drop_page(ctx, (fz_page*)page);
    }
    fz_catch(ctx) {
        fz_ignore_error(ctx);
    }
    return n;
}

#if OS_WIN || OS_DARWIN || defined(SUMATRA_HAVE_OPENSSL)

// Finds the unsigned signature widget named name; returns a kept reference the
// caller drops. The page that owns it is left loaded and returned in pageOut
// (caller drops it). Dropping that page before signing unbinds the annot
// ("annotation not bound to any page") if nothing else is holding it.
static pdf_annot* FindUnsignedSignatureWidget(fz_context* ctx, pdf_document* doc, Str name, int* pageNoOut,
                                              pdf_page** pageOut) {
    pdf_page* page = nullptr;
    pdf_annot* found = nullptr;
    fz_var(page);
    fz_var(found);
    fz_try(ctx) {
        int nPages = pdf_count_pages(ctx, doc);
        for (int pageIdx = 0; !found && pageIdx < nPages; pageIdx++) {
            page = pdf_load_page(ctx, doc, pageIdx);
            for (pdf_annot* w = pdf_first_widget(ctx, page); w; w = pdf_next_widget(ctx, w)) {
                if (pdf_widget_type(ctx, w) != PDF_WIDGET_TYPE_SIGNATURE || pdf_widget_is_signed(ctx, w)) {
                    continue;
                }
                char* wName = pdf_load_field_name(ctx, pdf_annot_obj(ctx, w));
                bool isMatch = str::Eq(Str(wName), name);
                fz_free(ctx, wName);
                if (isMatch) {
                    found = pdf_keep_annot(ctx, w);
                    if (pageNoOut) {
                        *pageNoOut = pageIdx + 1;
                    }
                    if (pageOut) {
                        *pageOut = page;
                    }
                    page = nullptr;
                    break;
                }
            }
            fz_drop_page(ctx, (fz_page*)page);
            page = nullptr;
        }
    }
    fz_always(ctx) {
        fz_drop_page(ctx, (fz_page*)page);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
    return found;
}

// Signing changed what the page draws, so the cached display list (captured
// before the signature appearance existed) has to go. The annotation list is
// left alone: the document is re-loaded right after saving.
static void DropCachedPageRendering(EngineMupdf* e, int pageNo) {
    ScopedRecursiveMutex scope(&e->pagesLock);
    FzPageInfo* pageInfo = e->PageInfoByPageNo(pageNo);
    if (!pageInfo) {
        return;
    }
    pageInfo->elementsNeedRebuilding = true;
    ScopedMutex rl(&e->renderLock);
    if (pageInfo->displayList) {
        fz_drop_display_list(e->Ctx(), pageInfo->displayList);
        pageInfo->displayList = nullptr;
    }
}

// Signs the document with a PKCS#7 certificate from a .pfx / .p12 file, either
// filling in an existing (unsigned) signature field or creating a new one.
// The signature isn't complete until the document is saved: mupdf reserves
// space for it here and computes the digest over the saved bytes, so the caller
// must follow this with EngineMupdfSaveUpdated() (incremental, so earlier
// signatures stay valid).
bool EngineMupdfSignDocument(EngineBase* engine, const PdfSignArgs& args, Str* errOut) {
    EngineMupdf* epdf = AsEngineMupdf(engine);
    if (!epdf || !epdf->pdfdoc) {
        return false;
    }
    // signing changes a form field value, which can regenerate appearances and
    // run form JavaScript, so it must happen on the base context (see BaseCtx)
    ScopedRecursiveMutex scope(&epdf->docLock);
    fz_context* ctx = epdf->BaseCtx(scope);

    pdf_pkcs7_signer* signer = nullptr;
    pdf_annot* widget = nullptr;
    pdf_page* page = nullptr;
    fz_image* graphic = nullptr;
    fz_buffer* imgBuf = nullptr;
    int pageNo = args.pageNo;
    bool ok = false;
    fz_var(signer);
    fz_var(widget);
    fz_var(page);
    fz_var(graphic);
    fz_var(imgBuf);
    fz_var(ok);
    fz_var(pageNo);

    static_assert(kPdfSignShowLabels == PDF_SIGNATURE_SHOW_LABELS);
    static_assert(kPdfSignShowDN == PDF_SIGNATURE_SHOW_DN);
    static_assert(kPdfSignShowDate == PDF_SIGNATURE_SHOW_DATE);
    static_assert(kPdfSignShowTextName == PDF_SIGNATURE_SHOW_TEXT_NAME);
    static_assert(kPdfSignShowGraphicName == PDF_SIGNATURE_SHOW_GRAPHIC_NAME);

    fz_try(ctx) {
#if OS_WIN
        if (args.certThumbprint) {
            signer = pkcs7_windows_read_store(ctx, CStrTemp(args.certThumbprint));
        } else {
            signer = pkcs7_windows_read_pfx(ctx, CStrTemp(args.certPath), CStrTemp(args.certPassword));
        }
        // Check the signer we actually use, even if the configured file was
        // replaced after the server started.
        if (len(args.requiredSha256) && !str::EqI(args.requiredSha256, SignerSha256Temp(signer))) {
            fz_throw(ctx, FZ_ERROR_ARGUMENT, "unauthorized signing certificate");
        }
#else
        if (len(args.requiredSha256)) {
            fz_throw(ctx, FZ_ERROR_ARGUMENT, "certificate pinning unavailable");
        }
        if (args.certThumbprint) {
            fz_throw(ctx, FZ_ERROR_ARGUMENT, "the system certificate store is unavailable");
        }
#if OS_DARWIN
        signer = pkcs7_mac_read_pfx(ctx, CStrTemp(args.certPath), CStrTemp(args.certPassword));
#else
        signer = pkcs7_openssl_read_pfx(ctx, CStrTemp(args.certPath), CStrTemp(args.certPassword));
#endif
#endif
        if (args.fieldName) {
            widget = FindUnsignedSignatureWidget(ctx, epdf->pdfdoc, args.fieldName, &pageNo, &page);
            if (!widget) {
                fz_throw(ctx, FZ_ERROR_ARGUMENT, "signature field '%s' is gone", CStrTemp(args.fieldName));
            }
        } else {
            page = pdf_load_page(ctx, epdf->pdfdoc, pageNo - 1);
            // the name only has to be unique; mupdf doesn't check, so make it
            // unlikely to collide with fields the document already has
            TempStr name = fmt("SumatraSignature%d", pdf_count_signatures(ctx, epdf->pdfdoc) + 1);
            widget = pdf_create_signature_widget(ctx, page, CStrTemp(name));
            if (!args.rect.IsEmpty()) {
                pdf_set_annot_rect(ctx, widget, ToFzRect(args.rect));
            }
        }
        // The field's /Lock is what the signature's FieldMDP transform locks.
        // mupdf gives a new field /Lock /Action /All, which makes every later
        // signature a change this one forbids (discussion #6315), so an
        // approval signature gets none; "lock fields" keeps / adds it, and
        // "lock document" adds the PDF 2.0 /P 1 our set_value patch copies
        // into the transform. /SumatraCertify is the DocMDP level the same
        // patch turns into the certification, inside the signed section.
        pdf_begin_operation(ctx, epdf->pdfdoc, "Prepare signature");
        fz_try(ctx) {
            pdf_obj* wobj = pdf_annot_obj(ctx, widget);
            if (args.lockFields || args.lockDocument) {
                pdf_obj* lock = pdf_dict_put_dict(ctx, wobj, PDF_NAME(Lock), 2);
                pdf_dict_put(ctx, lock, PDF_NAME(Action), PDF_NAME(All));
                if (args.lockDocument) {
                    pdf_dict_put_int(ctx, lock, PDF_NAME(P), 1);
                }
            } else if (len(args.fieldName) == 0) {
                pdf_dict_del(ctx, wobj, PDF_NAME(Lock));
            }
            if (args.certifyLevel > 0) {
                pdf_dict_puts_drop(ctx, wobj, "SumatraCertify", pdf_new_int(ctx, args.certifyLevel));
            }
            pdf_end_operation(ctx, epdf->pdfdoc);
        }
        fz_catch(ctx) {
            pdf_abandon_operation(ctx, epdf->pdfdoc);
            fz_rethrow(ctx);
        }
        if (args.imagePath) {
            Str imgData = file::ReadFile(args.imagePath);
            if (len(imgData) == 0) {
                fz_throw(ctx, FZ_ERROR_ARGUMENT, "could not read signature image");
            }
            imgBuf = fz_new_buffer_from_copied_data(ctx, (const unsigned char*)imgData.s, (size_t)len(imgData));
            str::Free(imgData);
            graphic = fz_new_image_from_buffer(ctx, imgBuf);
        }
        const char* reason = args.reason ? CStrTemp(args.reason) : nullptr;
        const char* location = args.location ? CStrTemp(args.location) : nullptr;
        // PDF_SIGNATURE_DEFAULT_APPEARANCE, minus the logo: that draws mupdf's
        // logo into the signature, which has no business in a user's document
        int appearance = args.appearanceFlags >= 0 ? args.appearanceFlags : kPdfSignDefaultAppearance;
        appearance &= ~PDF_SIGNATURE_SHOW_LOGO;
        // note: mupdf draws the reason / location into the signature's
        // appearance but doesn't put /Reason and /Location in the signature
        // dictionary, and they can't be added afterwards: signing already
        // reserved a /ByteRange for the bytes as they are now, so any extra
        // dictionary entry shifts the offsets and invalidates the signature.
        pdf_sign_signature(ctx, widget, signer, appearance, graphic, reason, location);
        ok = true;
    }
    fz_always(ctx) {
        fz_drop_image(ctx, graphic);
        fz_drop_buffer(ctx, imgBuf);
        pdf_drop_annot(ctx, widget);
        fz_drop_page(ctx, (fz_page*)page);
        pdf_drop_signer(ctx, signer);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        if (errOut) {
            *errOut = str::Dup(Str(fz_caught_message(ctx)));
        }
        return false;
    }
    if (ok) {
        DropCachedPageRendering(epdf, pageNo);
        epdf->modifiedAnnotations = true;
    }
    return ok;
}

// Certificates in the current user's Personal store that have a private key
// and are currently valid. Labels are what the Sign Document drop-down shows;
// thumbprints are what EngineMupdfSignDocument wants in certThumbprint.
#if OS_WIN
void ListWindowsSigningCertificates(StrVec& thumbprints, StrVec& labels) {
    thumbprints.Reset();
    labels.Reset();
    HCERTSTORE hStore = CertOpenSystemStoreW(0, L"MY");
    if (!hStore) {
        return;
    }
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(hStore, cert)) != nullptr) {
        DWORD provSz = 0;
        if (!CertGetCertificateContextProperty(cert, CERT_KEY_PROV_INFO_PROP_ID, nullptr, &provSz)) {
            continue;
        }
        if (cert->pCertInfo) {
            if (CompareFileTime(&cert->pCertInfo->NotBefore, &now) > 0) {
                continue;
            }
            if (CompareFileTime(&cert->pCertInfo->NotAfter, &now) < 0) {
                continue;
            }
            BYTE ku[2]{};
            if (CertGetIntendedKeyUsage(X509_ASN_ENCODING, cert->pCertInfo, ku, sizeof(ku))) {
                if ((ku[0] & CERT_DIGITAL_SIGNATURE_KEY_USAGE) == 0) {
                    continue;
                }
            }
        }
        BYTE hash[20];
        DWORD hashLen = sizeof(hash);
        if (!CertGetCertificateContextProperty(cert, CERT_HASH_PROP_ID, hash, &hashLen) || hashLen != 20) {
            continue;
        }
        char hex[41];
        for (DWORD i = 0; i < 20; i++) {
            snprintf(hex + (i * 2), 3, "%02X", hash[i]);
        }
        WCHAR nameW[256]{};
        CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, nameW, dimof(nameW));
        TempStr name = ToUtf8Temp(WStr(nameW));
        if (len(name) == 0) {
            name = StrL("(unnamed)");
        }
        SYSTEMTIME st{};
        if (cert->pCertInfo) {
            FileTimeToSystemTime(&cert->pCertInfo->NotAfter, &st);
        }
        TempStr label = st.wYear ? fmt("%s (expires %04d-%02d-%02d)", name, st.wYear, st.wMonth, st.wDay) : name;
        thumbprints.Append(Str(hex, 40));
        labels.Append(label);
    }
    CertCloseStore(hStore, 0);
}
#else
void ListWindowsSigningCertificates(StrVec&, StrVec&) {}
#endif

#else

bool EngineMupdfSignDocument(EngineBase*, const PdfSignArgs&, Str* errOut) {
    if (errOut) {
        *errOut = str::Dup(StrL("signing a PDF is not available on this platform"));
    }
    return false;
}

void ListWindowsSigningCertificates(StrVec&, StrVec&) {}

#endif
