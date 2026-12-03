/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/MacTypesHide.h"
#define BOOL MacObjcBool
#import <Vision/Vision.h>
#undef BOOL
#include "base/MacTypesShow.h"

#include "Ocr.h"

static NSString* MacLanguageTag(Str language) {
    // Keep existing Tesseract language codes usable with Vision.
    static const struct {
        const char* tess;
        const char* tag;
    } aliases[] = {
        {"eng", "en"}, {"deu", "de"}, {"fra", "fr"}, {"ita", "it"}, {"spa", "es"}, {"por", "pt"},
        {"nld", "nl"}, {"pol", "pl"}, {"rus", "ru"}, {"ukr", "uk"}, {"jpn", "ja"}, {"kor", "ko"},
        {"chi_sim", "zh-Hans"}, {"chi_tra", "zh-Hant"}, {"ara", "ar"}, {"heb", "he"},
        {"tur", "tr"}, {"ces", "cs"}, {"dan", "da"}, {"swe", "sv"}, {"nor", "no"}, {"fin", "fi"},
        {"vie", "vi"}, {"tha", "th"}, {"hin", "hi"}, {"ron", "ro"}, {"ind", "id"}, {"ell", "el"},
    };
    for (const auto& alias : aliases) {
        if (str::EqI(language, Str(alias.tess))) {
            return [NSString stringWithUTF8String:alias.tag];
        }
    }
    auto* text = [[NSString alloc] initWithBytes:language.s length:len(language) encoding:NSUTF8StringEncoding];
    return [NSLocale canonicalLanguageIdentifierFromString:text];
}

static NSString* SupportedMacLanguage(Str language, NSArray<NSString*>* supported) {
    NSString* tag = MacLanguageTag(language);
    if (!tag.length) {
        return nil;
    }
    for (NSString* candidate in supported) {
        if ([candidate caseInsensitiveCompare:tag] == NSOrderedSame) {
            return candidate;
        }
    }
    NSString* prefix = [tag stringByAppendingString:@"-"];
    for (NSString* candidate in supported) {
        if ([candidate hasPrefix:prefix]) {
            return candidate;
        }
    }
    return nil;
}

struct MacOcr final : NativeOcr {
    VNRecognizeTextRequest* request;

    explicit MacOcr(VNRecognizeTextRequest* request) : request(request) {}
    int MaxSide() const override { return 5000; }
    bool Recognize(const OcrImage&, OcrResult&, AtomicInt*) override;
};

static void ReadVisionLine(VNRecognizedText* line, const OcrImage& image, OcrResult& result) {
    NSString* text = line.string;
    if (!text.length) {
        return;
    }
    if (len(ToStr(result.text))) {
        result.text.AppendChar('\n');
    }
    result.text.Append(Str(text.UTF8String));
    NSCharacterSet* spaces = [NSCharacterSet whitespaceAndNewlineCharacterSet];
    NSUInteger start = 0;
    for (NSString* word in [text componentsSeparatedByCharactersInSet:spaces]) {
        NSRange range = NSMakeRange(start, word.length);
        start += word.length + 1;
        if (!word.length) {
            continue;
        }
        VNRectangleObservation* box = [line boundingBoxForRange:range error:nullptr];
        if (!box || CGRectIsEmpty(box.boundingBox)) {
            continue;
        }
        CGRect rect = box.boundingBox;
        result.words.Append(Str(word.UTF8String));
        VecAppend(result.boxes, Rect::FromXY((int)floor(CGRectGetMinX(rect) * image.width),
                                             (int)floor((1 - CGRectGetMaxY(rect)) * image.height),
                                             (int)ceil(CGRectGetMaxX(rect) * image.width),
                                             (int)ceil((1 - CGRectGetMinY(rect)) * image.height)));
    }
}

bool MacOcr::Recognize(const OcrImage& image, OcrResult& result, AtomicInt* cancelled) {
    @autoreleasepool {
        auto provider = CGDataProviderCreateWithData(nullptr, image.pixels, (size_t)image.stride * image.height,
                                                     [](void*, const void*, size_t) {});
        if (!provider) {
            return false;
        }
        auto space = CGColorSpaceCreateDeviceGray();
        auto bitmap = CGImageCreate(image.width, image.height, 8, 8, image.stride, space, kCGImageAlphaNone,
                                    provider, nullptr, false, kCGRenderingIntentDefault);
        CGColorSpaceRelease(space);
        CGDataProviderRelease(provider);
        if (!bitmap) {
            return false;
        }
        auto* handler = [[VNImageRequestHandler alloc] initWithCGImage:bitmap options:@{}];
        CGImageRelease(bitmap);
        if (![handler performRequests:@[request] error:nullptr] || (cancelled && AtomicIntGet(cancelled))) {
            return false;
        }
        for (VNRecognizedTextObservation* observation in request.results) {
            VNRecognizedText* line = [[observation topCandidates:1] firstObject];
            ReadVisionLine(line, image, result);
        }
        return true;
    }
}

NativeOcr* NewMacOcr(Str language) {
    if (@available(macOS 12.0, *)) {
        @autoreleasepool {
            auto* request = [[VNRecognizeTextRequest alloc] init];
            request.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
            auto* supported = [request supportedRecognitionLanguagesAndReturnError:nullptr];
            NSMutableArray<NSString*>* chosen = [NSMutableArray array];
            StrVec codes;
            Split(&codes, language, StrL("+"));
            for (Str code : codes) {
                NSString* tag = SupportedMacLanguage(code, supported);
                if (!tag) {
                    return nullptr;
                }
                [chosen addObject:tag];
            }
            request.recognitionLanguages = chosen;
            return new MacOcr(request);
        }
    }
    return nullptr;
}

void ListMacOcrLanguages(StrVec& codes, StrVec& labels) {
    if (@available(macOS 12.0, *)) {
        @autoreleasepool {
            auto* request = [[VNRecognizeTextRequest alloc] init];
            request.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
            for (NSString* tag in [request supportedRecognitionLanguagesAndReturnError:nullptr]) {
                Str code(tag.UTF8String);
                if (!len(code) || codes.FindI(code) >= 0) {
                    continue;
                }
                NSString* display = [[NSLocale currentLocale] localizedStringForLocaleIdentifier:tag];
                Str name(display.UTF8String);
                codes.Append(code);
                labels.Append(len(name) ? fmt("%s (%s)", name, code) : code);
            }
        }
    }
}
