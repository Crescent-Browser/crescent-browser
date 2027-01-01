// Copyright 2026 Crescent Authors. MIT License.
// Capture Page (crescent/page_capture_policy.h has the rules). Definitions in
// page_capture.cc, compiled into //chrome/browser/ui/views/frame:browser_view.
#pragma once

class BrowserWindowInterface;
namespace content {
class RenderFrameHost;
class WebContents;
}

namespace crescent {

// The active tab shows a live page that can be captured (not one that
// DisableScreenshots or enterprise screenshot protection covers, and not
// while a full-page capture runs on it).
bool CanCapturePage(BrowserWindowInterface* browser);

// A page that no picture may be taken of: by DisableScreenshots, or by enterprise screenshot protection.
bool IsCaptureBlocked(content::WebContents* contents);

// The same question of one tab's page, on show or not: a script's
// `crescent screenshot` asks it (crescent/control_browser.cc).
bool CanCaptureContents(content::WebContents* contents);

// Save the decoded pixels of the image selected in this frame as a PNG.
bool CanCaptureContextImage(BrowserWindowInterface* browser, content::RenderFrameHost* frame);
void CaptureContextImage(BrowserWindowInterface* browser, content::RenderFrameHost* frame);

// And, for the whole page: DevTools policy allows inspecting it (the capture
// uses the DevTools protocol).
bool CanCopyFullPageCapture(BrowserWindowInterface* browser);

// Shift+Cmd+2: dims the page; the area dragged over it is copied to the
// clipboard. Escape, or Shift+Cmd+2 again, ends it without a capture.
void StartAreaCapture(BrowserWindowInterface* browser);

// Copies the whole page, below the fold too, to the clipboard. With a
// debugger (DevTools, an extension's) on the page it says so instead.
void CopyFullPageCapture(BrowserWindowInterface* browser);

// "Capture in Portrait Mode": the whole page, 720 DIPs wide, on a card of the
// Space's gradient with a shadow, saved as a PNG through a Save panel (a test
// run saves it to the capture folder instead). Same limits as the full-page
// capture.
bool CanCapturePortrait(BrowserWindowInterface* browser);
void CapturePortrait(BrowserWindowInterface* browser);

}  // namespace crescent
