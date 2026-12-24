// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_open_mac.h"

#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <sys/stat.h>

#include <utility>

#include "base/apple/bridging.h"
#include "base/apple/foundation_util.h"
#include "base/functional/callback.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/bind_post_task.h"

namespace crescent {

struct HeldDownload::Reference {
  NSURL* __strong url;
};

HeldDownload::HeldDownload(std::unique_ptr<Reference> reference, base::ScopedPlatformFile file) : reference_(std::move(reference)), file_(std::move(file)) {}
HeldDownload::~HeldDownload() = default;

std::unique_ptr<HeldDownload> HeldDownload::Hold(const base::FilePath& path, base::ScopedPlatformFile file) {
  @autoreleasepool {
    struct stat held;
    if (!file.is_valid() || fstat(file.get(), &held) != 0) return nullptr;
    NSURL* url = [base::apple::FilePathToNSURL(path) fileReferenceURL];
    if (!url || !url.isFileReferenceURL) return nullptr;
    // The reference was made from the path, so it is asked which file it means.
    NSURL* at = url.filePathURL;
    struct stat meant;
    if (!at || lstat(base::apple::NSURLToFilePath(at).value().c_str(), &meant) != 0 || meant.st_dev != held.st_dev || meant.st_ino != held.st_ino) return nullptr;
    auto reference = std::make_unique<Reference>();
    reference->url = url;
    return std::unique_ptr<HeldDownload>(new HeldDownload(std::move(reference), std::move(file)));
  }
}

base::FilePath HeldDownload::WhereNow() const {
  @autoreleasepool {
    NSURL* at = reference_->url.filePathURL;
    return at ? base::apple::NSURLToFilePath(at) : base::FilePath();
  }
}

// static
void HeldDownload::Open(std::unique_ptr<HeldDownload> held, const base::FilePath& app, base::OnceCallback<void(bool)> done) {
  NSURL* url = held->reference_->url;
  __block std::unique_ptr<HeldDownload> kept = std::move(held);
  __block base::OnceCallback<void(bool)> answer = base::BindPostTaskToCurrentDefault(std::move(done));
  [NSWorkspace.sharedWorkspace openURLs:@[ url ]
                   withApplicationAtURL:base::apple::FilePathToNSURL(app)
                          configuration:[NSWorkspaceOpenConfiguration configuration]
                      completionHandler:^(NSRunningApplication* opened, NSError* error) {
                        kept.reset();
                        if (answer) std::move(answer).Run(error == nil);
                      }];
}

base::FilePath DefaultAppForDownload(const base::FilePath& file_name) {
  @autoreleasepool {
    const std::string extension = file_name.FinalExtension();
    if (extension.size() < 2) return base::FilePath();
    UTType* type = [UTType typeWithFilenameExtension:base::SysUTF8ToNSString(extension.substr(1))];
    NSURL* app = type ? [NSWorkspace.sharedWorkspace URLForApplicationToOpenContentType:type] : nil;
    return app ? base::apple::NSURLToFilePath(app) : base::FilePath();
  }
}

base::FilePath ProgramOfApp(const base::FilePath& app) {
  @autoreleasepool {
    // Read from the disk each time: NSBundle keeps what it read of an app before.
    NSDictionary* info = CFBridgingRelease(CFBundleCopyInfoDictionaryInDirectory(base::apple::NSToCFPtrCast(base::apple::FilePathToNSURL(app))));
    NSString* name = base::apple::ObjCCast<NSString>(info[@"CFBundleExecutable"]);
    // A name and no path: "Contents/MacOS/" is where macOS looks.
    if (!name.length || [name containsString:@"/"] || [name isEqualToString:@"."] || [name isEqualToString:@".."]) return base::FilePath();
    return app.Append("Contents/MacOS").Append(base::SysNSStringToUTF8(name));
  }
}

}  // namespace crescent
