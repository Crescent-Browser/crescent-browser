// Copyright 2026 Crescent Authors. MIT License.
// AppKit's part of the cover (plan_end_cover.h).
#include "crescent/plan_end_cover.h"

#import <AppKit/AppKit.h>

#include "net/base/apple/url_conversions.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace crescent::plan_end {

void SetCoveredWindowClose(gfx::NativeWindow window, bool enabled) {
  // (nil for a window another process draws: nothing to do then.)
  [[window.GetNativeNSWindow() standardWindowButton:NSWindowCloseButton] setEnabled:enabled];
}

std::vector<views::Widget*> FreeWidgets() {
  std::vector<views::Widget*> widgets;
  for (NSWindow* window in NSApp.windows)
    if (views::Widget* widget = views::Widget::GetWidgetForNativeWindow(gfx::NativeWindow(window)); widget && !widget->parent()) widgets.push_back(widget);
  return widgets;
}

void OpenOutsideThisBrowser(const GURL& url) {
  NSURL* page = net::NSURLWithGURL(url);
  if (!page) return;
  NSWorkspace* workspace = NSWorkspace.sharedWorkspace;
  NSURL* browser = [workspace URLForApplicationToOpenURL:page];
  if (!browser || [[NSBundle bundleWithURL:browser].bundleIdentifier isEqualToString:NSBundle.mainBundle.bundleIdentifier])
    browser = [workspace URLForApplicationWithBundleIdentifier:@"com.apple.Safari"];
  if (!browser) return;
  [workspace openURLs:@[ page ] withApplicationAtURL:browser configuration:[NSWorkspaceOpenConfiguration configuration] completionHandler:nil];
}

}  // namespace crescent::plan_end
