// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/desktop_picture.h"

#import <AppKit/AppKit.h>
#import <ColorSync/ColorSync.h>

#include <string_view>

#include "base/apple/bridging.h"
#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/files/file_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/uuid.h"

namespace crescent {
namespace {

// What macOS names for a colour, an album, and every desktop of Apple's that moves or is drawn. It is a picture, but only sometimes the one that is shown.
constexpr char kStandIn[] = "/System/Library/CoreServices/DefaultDesktop.heic";

NSDictionary* Dictionary(id value) { return base::apple::ObjCCast<NSDictionary>(value); }
NSString* Words(id value) { return base::apple::ObjCCast<NSString>(value); }
NSDictionary* Plist(NSData* data) { return data ? Dictionary([NSPropertyListSerialization propertyListWithData:data options:NSPropertyListImmutable format:nil error:nil]) : nil; }

// The first choice of one place in the system's list. The places are written in two ways. The list is the system's own and may change: nothing in it is taken for granted.
NSDictionary* ChoiceAt(id place) {
  // "linked": the desktop goes with the screen saver. What was chosen the other way before may still be there.
  const bool linked = [Words(Dictionary(place)[@"Type"]) isEqualToString:@"linked"];
  for (NSString* kind in linked ? @[ @"Linked", @"Desktop" ] : @[ @"Desktop", @"Linked" ]) {
    NSArray* const choices = base::apple::ObjCCast<NSArray>(Dictionary(Dictionary(Dictionary(place)[kind])[@"Content"])[@"Choices"]);
    if (NSDictionary* const first = Dictionary(choices.firstObject)) return first;
  }
  return nil;
}

base::FilePath There(const base::FilePath& file) { return base::PathIsReadable(file) && !base::DirectoryExists(file) ? file : base::FilePath(); }

// What the system's list says where the stand-in was named.
base::FilePath FromList(const DesktopPictureAsk& ask, const base::FilePath& support) {
  const base::FilePath folder = support.AppendASCII("com.apple.wallpaper");
  NSDictionary* const list = Plist([NSData dataWithContentsOfURL:base::apple::FilePathToNSURL(folder.AppendASCII("Store").AppendASCII("Index.plist"))]);
  NSDictionary* choice = ask.display.empty() ? nil : ChoiceAt(Dictionary(list[@"Displays"])[base::SysUTF8ToNSString(ask.display)]);
  if (!choice) choice = ChoiceAt(list[@"AllSpacesAndDisplays"]);
  if (!choice) choice = ChoiceAt(list[@"SystemDefault"]);
  NSString* const provider = Words(choice[@"Provider"]);
  // Nobody chose anything: then the stand-in is what is shown.
  if ([provider isEqualToString:@"default"]) return There(ask.file);
  if ([provider isEqualToString:@"com.apple.wallpaper.choice.aerials"]) {
    const std::string id = base::SysNSStringToUTF8(Words(Plist(base::apple::ObjCCast<NSData>(choice[@"Configuration"]))[@"assetID"]));
    // It becomes the name of a file.
    if (!base::Uuid::ParseCaseInsensitive(id).is_valid()) return base::FilePath();
    return There(folder.AppendASCII("aerials").AppendASCII("videos").AppendASCII(id + ".mov"));
  }
  if ([provider isEqualToString:@"com.apple.wallpaper.choice.image"]) {
    NSDictionary* const file = Dictionary(base::apple::ObjCCast<NSArray>(choice[@"Files"]).firstObject);
    NSString* const at = Words(file[@"relative"]);
    NSURL* const url = at ? [NSURL URLWithString:at] : nil;
    return url.fileURL ? There(base::apple::NSURLToFilePath(url)) : base::FilePath();
  }
  return base::FilePath();
}

}  // namespace

DesktopPictureAsk AskForDesktopPicture(gfx::NativeWindow window) {
  DesktopPictureAsk ask;
  NSScreen* const screen = window.GetNativeNSWindow().screen ?: NSScreen.mainScreen;
  if (!screen) return ask;
  if (NSURL* const url = [NSWorkspace.sharedWorkspace desktopImageURLForScreen:screen]; url.fileURL) ask.file = base::apple::NSURLToFilePath(url);
  const CGDirectDisplayID id = base::apple::ObjCCast<NSNumber>(screen.deviceDescription[@"NSScreenNumber"]).unsignedIntValue;
  if (base::apple::ScopedCFTypeRef<CFUUIDRef> uuid(CGDisplayCreateUUIDFromDisplayID(id)); uuid) {
    ask.display = base::SysCFStringRefToUTF8(base::apple::ScopedCFTypeRef<CFStringRef>(CFUUIDCreateString(nullptr, uuid.get())).get());
  }
  // The system's, not Crescent's own: a person may have chosen another for Crescent.
  ask.dark = [[NSUserDefaults.standardUserDefaults stringForKey:@"AppleInterfaceStyle"] isEqualToString:@"Dark"];
  return ask;
}

base::FilePath FindDesktopPicture(const DesktopPictureAsk& ask, const base::FilePath& support) {
  if (ask.file.empty()) return base::FilePath();
  if (ask.file.value() == kStandIn) return FromList(ask, support);
  // One of Apple's that is fetched when it is chosen: the file only says which.
  if (ask.file.MatchesExtension(".madesktop")) {
    NSDictionary* const says = Plist([NSData dataWithContentsOfURL:base::apple::FilePathToNSURL(ask.file)]);
    const base::FilePath name = base::FilePath::FromUTF8Unsafe(base::SysNSStringToUTF8(Words(says[@"mobileAssetID"])) + ".heic");
    if (name.BaseName() != name || name.value() == ".heic") return base::FilePath();
    return There(support.AppendASCII("com.apple.mobileAssetDesktop").Append(name));
  }
  return There(ask.file);
}

base::FilePath DesktopPictureFolder() { return base::apple::GetUserLibraryPath().AppendASCII("Application Support"); }

}  // namespace crescent
