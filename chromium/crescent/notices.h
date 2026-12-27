// Copyright 2026 Crescent Authors. MIT License.
// Crescent notices shown on Chromium's toast infrastructure. Informational
// only: no buttons, gone once read (see notice_policy.h).
#pragma once

#include <string>

class BrowserWindowInterface;
namespace content { class WebContents; }

namespace crescent {

// With page bars the toolbar that would anchor Chromium's zoom bubble is
// hidden, so Crescent shows the zoom level as a notice. Returns true if it did
// (the caller then skips the bubble).
bool ShowZoomNotice(BrowserWindowInterface* browser, content::WebContents* contents);

// Capture Page's "Capture copied" (crescent/page_capture.cc); a showing one is
// updated in place.
void ShowCaptureNotice(BrowserWindowInterface* browser, const std::u16string& text);

// What became of a tab the person archived on another computer (crescent/archive_elsewhere.cc).
void ShowArchiveNotice(BrowserWindowInterface* browser, const std::u16string& text);

}  // namespace crescent
