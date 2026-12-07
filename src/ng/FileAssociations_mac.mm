/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's File Associations dialog asks Windows to open its default app
// picker. On macOS an app may make itself the default itself, through Launch
// Services, for the content types its Info.plist declares
// (cmd/helper/ng-mac-bundle.ts).

#include "base/Base.h"

// AppKit's MacTypes and the `defer:` parameter collide with ours
#include "base/MacTypesHide.h"
#define BOOL MacObjcBool
#pragma push_macro("defer")
#undef defer
#import <AppKit/AppKit.h>
#pragma pop_macro("defer")
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#undef BOOL
#include "base/MacTypesShow.h"

#include "base/UITask.h"

#include "FileAssociations.h"

#include "SumatraLog.h"

// only an app launched from its bundle can be registered: Launch Services
// knows the bundle, not a bare executable
bool CanConfigureFileAssociations() {
    @autoreleasepool {
        NSBundle* b = [NSBundle mainBundle];
        return [[b bundlePath] hasSuffix:@".app"] && [b bundleIdentifier] != nil;
    }
}

static NSString* ToNs(Str s) {
    if (!s.s) {
        return @"";
    }
    return [[NSString alloc] initWithBytes:s.s length:(NSUInteger)len(s) encoding:NSUTF8StringEncoding];
}

static UTType* TypeForExt(Str ext) {
    NSString* s = ToNs(ext);
    if (!s) {
        return nil;
    }
    // an extension no app declares gets a dynamic type, which Launch Services
    // matches against our CFBundleTypeExtensions
    return [UTType typeWithFilenameExtension:s];
}

bool IsDefaultAppForExt(Str ext) {
    @autoreleasepool {
        UTType* t = TypeForExt(ext);
        if (!t) {
            return false;
        }
        NSString* ourId = [[NSBundle mainBundle] bundleIdentifier];
        NSString* id = nil;
        if (@available(macOS 12.0, *)) {
            NSURL* app = [[NSWorkspace sharedWorkspace] URLForApplicationToOpenContentType:t];
            id = app ? [[NSBundle bundleWithURL:app] bundleIdentifier] : nil;
        } else {
            CFStringRef h = LSCopyDefaultRoleHandlerForContentType((__bridge CFStringRef)t.identifier, kLSRolesAll);
            id = (__bridge_transfer NSString*)h;
        }
        return ourId && id && [ourId isEqualToString:id];
    }
}

struct SetDefaultJob {
    int pending = 0;
    int failed = 0;
    Func0 onDone;
};

static void FinishSetDefault(SetDefaultJob* job) {
    logf("SetDefaultAppForExts: done, %d failed\n", job->failed);
    job->onDone.Call();
    delete job;
}

// macOS 11: the older, synchronous Launch Services call
static void SetDefaultAppLegacy(SetDefaultJob* job, Str ext, UTType* t) {
    NSString* ourId = [[NSBundle mainBundle] bundleIdentifier];
    OSStatus st =
        LSSetDefaultRoleHandlerForContentType((__bridge CFStringRef)t.identifier, kLSRolesAll, (__bridge CFStringRef)ourId);
    if (st != noErr) {
        logf("SetDefaultAppForExts: '%s' failed: %d\n", ext, (int)st);
        job->failed++;
    }
}

API_AVAILABLE(macos(12.0))
static void SetDefaultApp(SetDefaultJob* job, Str ext, UTType* t) {
    job->pending++;
    NSURL* ourApp = [[NSBundle mainBundle] bundleURL];
    NSString* extNs = ToNs(ext);
    [[NSWorkspace sharedWorkspace] setDefaultApplicationAtURL:ourApp
                                            toOpenContentType:t
                                            completionHandler:^(NSError* err) {
                                              dispatch_async(dispatch_get_main_queue(), ^{
                                                if (err) {
                                                    logf("SetDefaultAppForExts: '%s' failed: %s\n",
                                                         Str([extNs UTF8String]),
                                                         Str([[err localizedDescription] UTF8String]));
                                                    job->failed++;
                                                }
                                                if (--job->pending == 0) {
                                                    uitask::Post(MkFunc0(FinishSetDefault, job), "SetDefaultApp");
                                                }
                                              });
                                            }];
}

void SetDefaultAppForExts(const StrVec& exts, const Func0& onDone) {
    @autoreleasepool {
        auto* job = new SetDefaultJob();
        job->onDone = onDone;
        job->pending = 1;
        for (Str ext : exts) {
            UTType* t = TypeForExt(ext);
            if (!t) {
                logf("SetDefaultAppForExts: no type for '%s'\n", ext);
                job->failed++;
                continue;
            }
            if (@available(macOS 12.0, *)) {
                SetDefaultApp(job, ext, t);
            } else {
                SetDefaultAppLegacy(job, ext, t);
            }
        }
        if (--job->pending == 0) {
            uitask::Post(MkFunc0(FinishSetDefault, job), "SetDefaultApp");
        }
    }
}
