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

// A line of text as a notice: Capture Page's "Capture copied" (crescent/page_capture.cc) and what a command of commands.jsonc says when it stopped
// (crescent/command_actions.h). A showing one is updated in place.
void ShowTextNotice(BrowserWindowInterface* browser, const std::u16string& text);

// The name capture used before the commands used the notice too.
inline void ShowCaptureNotice(BrowserWindowInterface* browser, const std::u16string& text) { ShowTextNotice(browser, text); }

}  // namespace crescent
