// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_rules_mac.h"

#import <Cocoa/Cocoa.h>

#include "base/apple/foundation_util.h"
#include "crescent/download_rules_files.h"

namespace crescent {

TrashResult MoveDownloadToTrash(const config::CleanupRecord& record, const base::FilePath& test_folder) {
  NSURL* reference = [base::apple::FilePathToNSURL(base::FilePath::FromUTF8Unsafe(record.path)) fileReferenceURL];
  NSURL* at = reference.filePathURL;
  if (!at) return TrashResult::kFailed;
  if (!HasRecordedFacts(record, base::apple::NSURLToFilePath(at)) || !IsRecordedDownloadFile(record)) return TrashResult::kNotTheFile;
  NSFileManager* manager = NSFileManager.defaultManager;
  BOOL moved = NO;
  if (test_folder.empty()) {
    moved = [manager trashItemAtURL:reference resultingItemURL:nil error:nil];
  } else {
    NSURL* to = [base::apple::FilePathToNSURL(test_folder) URLByAppendingPathComponent:at.lastPathComponent];
    moved = [manager moveItemAtURL:reference toURL:to error:nil];
  }
  return moved ? TrashResult::kMoved : TrashResult::kFailed;
}

}  // namespace crescent
