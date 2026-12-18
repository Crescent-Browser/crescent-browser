// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/command_path_mac.h"

#import <Foundation/Foundation.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "base/apple/foundation_util.h"

namespace crescent {

bool MacOpenStartsAProgram(const base::FilePath& path) {
  @autoreleasepool {
    NSDictionary<NSURLResourceKey, id>* values = [base::apple::FilePathToNSURL(path) resourceValuesForKeys:@[ NSURLIsAliasFileKey, NSURLContentTypeKey ] error:nil];
    UTType* type = values[NSURLContentTypeKey];
    // What cannot be told apart from a program counts as one.
    if (!type || [values[NSURLIsAliasFileKey] boolValue]) return true;
    for (NSString* identifier in @[ @"public.executable", @"com.apple.application", @"public.script", @"com.apple.internet-location", @"com.apple.web-internet-location" ]) {
      UTType* kind = [UTType typeWithIdentifier:identifier];
      if (kind && [type conformsToType:kind]) return true;
    }
    return false;
  }
}

}  // namespace crescent
