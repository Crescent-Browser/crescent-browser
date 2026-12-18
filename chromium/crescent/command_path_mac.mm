// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/command_path_mac.h"

#import <Foundation/Foundation.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "base/apple/foundation_util.h"
#include "base/files/file_util.h"
#include "base/strings/sys_string_conversions.h"

namespace crescent {

namespace {

// A location file is a few hundred bytes.
constexpr size_t kLocationFileBytes = 64 * 1024;

// Whether `type` conforms to one of the types `identifiers` name.
bool ConformsToOne(UTType* type, NSArray<NSString*>* identifiers) {
  for (NSString* identifier in identifiers) {
    UTType* kind = [UTType typeWithIdentifier:identifier];
    if (kind && [type conformsToType:kind]) return true;
  }
  return false;
}

}  // namespace

bool MacOpenStartsAProgram(const base::FilePath& path) {
  @autoreleasepool {
    NSDictionary<NSURLResourceKey, id>* values = [base::apple::FilePathToNSURL(path) resourceValuesForKeys:@[ NSURLIsAliasFileKey, NSURLContentTypeKey ] error:nil];
    UTType* type = values[NSURLContentTypeKey];
    // What cannot be told apart from a program counts as one.
    if (!type || [values[NSURLIsAliasFileKey] boolValue]) return true;
    return ConformsToOne(type, @[ @"public.executable", @"com.apple.application", @"public.script", @"com.apple.internet-location", @"com.apple.web-internet-location" ]);
  }
}

bool MacIsAliasFile(const base::FilePath& path) {
  @autoreleasepool {
    // The system calls a symbolic link an alias file too.
    NSDictionary<NSURLResourceKey, id>* values = [base::apple::FilePathToNSURL(path) resourceValuesForKeys:@[ NSURLIsAliasFileKey, NSURLIsSymbolicLinkKey ] error:nil];
    return [values[NSURLIsAliasFileKey] boolValue] && ![values[NSURLIsSymbolicLinkKey] boolValue];
  }
}

base::FilePath MacAliasHop(const base::FilePath& alias) {
  @autoreleasepool {
    // The alias file's own bookmark, resolved: what it names, alias or not. (Resolving the alias file itself would follow a chain of aliases to its end, past
    // any in the middle.)
    NSData* bookmark = [NSURL bookmarkDataWithContentsOfURL:base::apple::FilePathToNSURL(alias) error:nil];
    if (!bookmark) return base::FilePath();
    BOOL stale = NO;
    NSURL* target = [NSURL URLByResolvingBookmarkData:bookmark
                                              options:NSURLBookmarkResolutionWithoutUI | NSURLBookmarkResolutionWithoutMounting
                                        relativeToURL:nil
                                  bookmarkDataIsStale:&stale
                                                error:nil];
    return target ? base::apple::NSURLToFilePath(target) : base::FilePath();
  }
}

bool MacIsLocationFile(const base::FilePath& path) {
  @autoreleasepool {
    NSDictionary<NSURLResourceKey, id>* values = [base::apple::FilePathToNSURL(path) resourceValuesForKeys:@[ NSURLContentTypeKey ] error:nil];
    UTType* type = values[NSURLContentTypeKey];
    return type && ConformsToOne(type, @[ @"com.apple.internet-location", @"com.apple.web-internet-location" ]);
  }
}

std::optional<std::string> MacLocationAddress(const base::FilePath& path) {
  std::string bytes;
  if (!base::ReadFileToStringWithMaxSize(path, &bytes, kLocationFileBytes)) return std::nullopt;
  @autoreleasepool {
    NSData* data = [NSData dataWithBytes:bytes.data() length:bytes.size()];
    id list = [NSPropertyListSerialization propertyListWithData:data options:NSPropertyListImmutable format:nil error:nil];
    if (![list isKindOfClass:[NSDictionary class]]) return std::nullopt;
    id address = [static_cast<NSDictionary*>(list) objectForKey:@"URL"];
    if (![address isKindOfClass:[NSString class]]) return std::nullopt;
    return base::SysNSStringToUTF8(address);
  }
}

}  // namespace crescent
