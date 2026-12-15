// Copyright 2026 Crescent Authors. MIT License.
// Capture Page (port plan later backlog; the Crest study's Capture Page row):
// Shift+Cmd+2 dims the page and copies the area dragged over it to the
// clipboard; "Copy Full-Page Capture" copies the whole page, below the fold
// too; "Capture in Portrait Mode" puts the whole page on a gradient card with
// a shadow and saves it through a Save panel. Pure rules; the capture is
// crescent/page_capture.cc. Tested in sidebar_policy_smoke
// (PAGE_CAPTURE_POLICY_PASS).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"

namespace crescent {

enum class CaptureKind { kArea, kFullPage, kPortrait, kImage };

// A test run passes a folder: captures are saved there as PNG files instead
// of going to the clipboard, so QA never replaces what the person copied.
inline constexpr char kCaptureDirSwitch[] = "crescent-capture-dir";

// The page's content size in DIPs (CSS pixels times the browser zoom; what
// Page.captureScreenshot's clip takes) as the area a full-page capture takes.
// The bitmap stays within what the GPU reads back in one piece and what the
// browser can hold a few copies of: each side at most 16000 device pixels,
// and 32 million device pixels in all (128 MB a copy). A wider or taller page
// is cut, and the notice says so. Nothing for an empty or unreadable size.
inline constexpr int kMaxCaptureSideDevicePixels = 16000;
inline constexpr double kMaxCaptureDevicePixels = 32'000'000;
// An image saved from the right-click menu (CaptureKind::kImage) is refused,
// never scaled down, when it is outside the same limits. The renderer refuses it
// first: CaptureContextImage sends these two numbers with its request
// (RequestBitmapForContextNodeWithLimits, chrome_render_frame_observer.cc in
// 0004-pinned-stash-lifecycle.patch), so the limits live only here, and a huge
// bitmap is never made or copied to the browser process. Search by Image and
// Lens use Chromium's own request and are not limited by this.
inline bool ImageWithinCaptureLimits(int width, int height) {
  return width > 0 && height > 0 && width <= kMaxCaptureSideDevicePixels && height <= kMaxCaptureSideDevicePixels &&
         static_cast<double>(width) * height <= kMaxCaptureDevicePixels;
}
// What the browser accepts of the renderer's reply to that request, decided
// before any bitmap is allocated (the renderer is not trusted: a compromised
// one could send any numbers). The reply is a width, a height and a shared
// memory region that is not mapped yet (chrome.mojom.CrescentCaptureBitmap), not
// a skia BitmapN32 (which would allocate the bitmap while it is read) or a
// BigBuffer (which is copied or mapped while it is read): the region's length is
// known without mapping it, so this check runs before anything is mapped. Both
// sides within the limits, and a length of exactly 4 bytes (N32) a pixel, no
// more and no less. A reply that fails this is refused like an image that is
// too large.
inline constexpr uint64_t kCaptureBytesPerPixel = 4;
inline bool CaptureReplyShapeValid(int64_t width, int64_t height, uint64_t byte_length) {
  if (width < 1 || height < 1 || width > kMaxCaptureSideDevicePixels || height > kMaxCaptureSideDevicePixels) {
    return false;
  }
  if (!ImageWithinCaptureLimits(static_cast<int>(width), static_cast<int>(height))) return false;
  return byte_length == static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * kCaptureBytesPerPixel;
}
struct FullPageClip {
  int width = 0;
  int height = 0;
  bool cut = false;  // the page is larger than the capture
};
inline std::optional<FullPageClip> FullPageClipFor(double width, double height, double device_scale) {
  if (!std::isfinite(width) || !std::isfinite(height) || !std::isfinite(device_scale) || width < 1 || height < 1 ||
      device_scale <= 0) {
    return std::nullopt;
  }
  const double side = kMaxCaptureSideDevicePixels / device_scale;
  const double page_width = std::ceil(width), page_height = std::ceil(height);
  FullPageClip clip;
  clip.width = std::max(1, static_cast<int>(std::floor(std::min(page_width, side))));
  const double area_height = kMaxCaptureDevicePixels / (clip.width * device_scale * device_scale);
  clip.height = std::max(1, static_cast<int>(std::floor(std::min({page_height, side, area_height}))));
  clip.cut = clip.width < page_width || clip.height < page_height;
  return clip;
}

inline std::u16string CaptureNoticeText(CaptureKind kind, bool saved, const FullPageClip* clip = nullptr) {
  std::u16string text = kind == CaptureKind::kArea       ? u"Capture"
                        : kind == CaptureKind::kImage    ? u"Image capture"
                        : kind == CaptureKind::kPortrait ? u"Portrait capture"
                                                         : u"Full-page capture";
  text += saved ? u" saved" : u" copied";
  if (clip && clip->cut) {
    text += u" (cut to " + base::NumberToString16(clip->width) + u" × " + base::NumberToString16(clip->height) +
            u" px)";
  }
  return text;
}

inline std::u16string CaptureFailedText() {
  return u"Couldn't capture this page";
}

// Capture Image… refuses an image over the size limits, or one it couldn't
// read; the page itself is fine, so the notice names the image.
inline std::u16string ImageCaptureFailedText() {
  return u"Couldn't capture this image. It may be too large.";
}

// Enterprise screenshot protection (or DisableScreenshots) covers the page.
inline std::u16string CaptureBlockedText() {
  return u"Your organization doesn't allow capturing this page";
}

// Another DevTools client (DevTools itself, an extension's or a tool's
// debugger) is on the page: a capture would reset its device emulation.
inline std::u16string CaptureDebuggerText() {
  return u"A debugger is attached to this page: detach it to capture all of it";
}

// A Save panel for a portrait capture is already open: it takes one at a time.
inline std::u16string CaptureBusyText() {
  return u"Save the other capture first";
}

// The Save panel was answered but the file couldn't be written.
inline std::u16string CaptureSaveFailedText() {
  return u"Couldn't save the capture";
}

// Test-folder files: "area-1.png", "page-1.png", "portrait-1.png", … (the
// first name not taken).
inline std::string CaptureFileName(CaptureKind kind, int number) {
  const char* stem = kind == CaptureKind::kArea ? "area-" : kind == CaptureKind::kImage ? "image-"
                     : kind == CaptureKind::kPortrait ? "portrait-" : "page-";
  return std::string(stem) + base::NumberToString(number) + ".png";
}

// DevTools protocol messages for the full-page capture, sent in process
// (content::DevToolsAgentHost): the page's layout size, then a screenshot of
// all of it ("captureBeyondViewport").
inline std::string LayoutMetricsRequest(int id) {
  base::DictValue message;
  message.Set("id", id);
  message.Set("method", "Page.getLayoutMetrics");
  return base::WriteJson(message).value_or(std::string());
}
inline std::string FullPageScreenshotRequest(int id, const FullPageClip& clip) {
  base::DictValue area;
  area.Set("x", 0);
  area.Set("y", 0);
  area.Set("width", clip.width);
  area.Set("height", clip.height);
  area.Set("scale", 1);
  base::DictValue params;
  params.Set("format", "png");
  params.Set("captureBeyondViewport", true);
  params.Set("clip", std::move(area));
  base::DictValue message;
  message.Set("id", id);
  message.Set("method", "Page.captureScreenshot");
  message.Set("params", std::move(params));
  return base::WriteJson(message).value_or(std::string());
}

// A message from the page: a reply to one of those requests, or an event (no
// "id"). Nothing for an unreadable message.
struct ProtocolReply {
  std::optional<int> id;  // none for an event
  bool error = false;
  base::DictValue result;
};
inline std::optional<ProtocolReply> ParseProtocolReply(std::string_view json) {
  auto message = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!message) return std::nullopt;
  ProtocolReply reply;
  reply.id = message->FindInt("id");
  reply.error = message->Find("error") != nullptr;
  if (base::DictValue* result = message->FindDict("result")) reply.result = std::move(*result);
  return reply;
}

// The content size from Page.getLayoutMetrics in DIPs: "cssContentSize"
// times the browser zoom ("cssVisualViewport.zoom", CSS pixels to DIPs).
// ("contentSize" is in device pixels, so it isn't used.)
inline std::optional<std::pair<double, double>> ContentSizeOf(const base::DictValue& result) {
  const base::DictValue* size = result.FindDict("cssContentSize");
  if (!size) return std::nullopt;
  const std::optional<double> width = size->FindDouble("width");
  const std::optional<double> height = size->FindDouble("height");
  if (!width || !height) return std::nullopt;
  double zoom = 1;
  if (const base::DictValue* viewport = result.FindDict("cssVisualViewport")) {
    if (const std::optional<double> page_zoom = viewport->FindDouble("zoom");
        page_zoom && std::isfinite(*page_zoom) && *page_zoom > 0) {
      zoom = *page_zoom;
    }
  }
  return std::make_pair(*width * zoom, *height * zoom);
}

// The PNG bytes in Page.captureScreenshot's "data".
inline std::optional<std::vector<uint8_t>> DecodeScreenshotData(std::string_view base64) {
  if (base64.empty()) return std::nullopt;
  return base::Base64Decode(base64);
}
inline std::optional<std::vector<uint8_t>> ScreenshotPngOf(const base::DictValue& result) {
  const std::string* data = result.FindString("data");
  return data ? DecodeScreenshotData(*data) : std::nullopt;
}


// ---- Portrait mode -------------------------------------------------------
// The whole page, 720 DIPs wide (the Crest study's width), centred on a card
// of gradient with a margin round it and a soft shadow under the page. A
// display of 1.5x or more gets twice the pixels (1440 wide), so the result
// stays as sharp as the page was. The card is never taller than
// kMaxCaptureSideDevicePixels; a taller page is cut at its bottom edge, in the
// page's own proportions.
inline constexpr int kPortraitPageDips = 720;
inline constexpr int kPortraitMarginDips = 56;
inline constexpr int kPortraitRadiusDips = 12;
inline constexpr int kPortraitShadowSigmaDips = 14;  // blur of the shadow
inline constexpr int kPortraitShadowDropDips = 12;   // how far it sits below
struct PortraitLayout {
  int scale = 1;  // result pixels per DIP: 1 or 2
  int canvas_width = 0, canvas_height = 0;
  int page_x = 0, page_y = 0, page_width = 0, page_height = 0;  // where the page goes
  int source_height = 0;  // rows of the capture drawn (all unless cut)
  int radius = 0, shadow_sigma = 0, shadow_drop = 0;
  bool cut = false;
};
inline std::optional<PortraitLayout> PortraitLayoutFor(int source_width, int source_height, double device_scale) {
  if (source_width < 1 || source_height < 1 || !std::isfinite(device_scale) || device_scale <= 0) return std::nullopt;
  PortraitLayout layout;
  layout.scale = device_scale >= 1.5 ? 2 : 1;
  const int margin = kPortraitMarginDips * layout.scale;
  layout.page_x = layout.page_y = margin;
  layout.page_width = kPortraitPageDips * layout.scale;
  layout.canvas_width = layout.page_width + 2 * margin;
  const int max_page_height = kMaxCaptureSideDevicePixels - 2 * margin;
  const double wanted = std::ceil(static_cast<double>(source_height) * layout.page_width / source_width);
  layout.cut = wanted > max_page_height;
  layout.page_height = layout.cut ? max_page_height : std::max(1, static_cast<int>(wanted));
  layout.source_height = layout.cut ? std::max(1, static_cast<int>(std::floor(static_cast<double>(layout.page_height) *
                                                                                source_width / layout.page_width)))
                                    : source_height;
  layout.canvas_height = layout.page_height + 2 * margin;
  layout.radius = kPortraitRadiusDips * layout.scale;
  layout.shadow_sigma = kPortraitShadowSigmaDips * layout.scale;
  layout.shadow_drop = kPortraitShadowDropDips * layout.scale;
  return layout;
}

// ARGB colours (the sidebar's, the Space's accent) as the card's two ends.
// Alpha is dropped. A Space whose two ends are nearly the same (Eclipse's
// black, a flat custom look) would give a plain card, so its bottom end is
// pulled toward the accent. `own_ends` keeps both as they are: a colour wash
// is quiet, but its two ends are the look.
inline uint32_t MixPortraitColor(uint32_t from, uint32_t to, int percent_to) {
  const auto channel = [&](int shift) {
    const int a = static_cast<int>((from >> shift) & 0xFF), b = static_cast<int>((to >> shift) & 0xFF);
    return static_cast<uint32_t>((a * (100 - percent_to) + b * percent_to + 50) / 100) << shift;
  };
  return 0xFF000000u | channel(16) | channel(8) | channel(0);
}
struct PortraitBackdrop {
  uint32_t top = 0xFF000000u, bottom = 0xFF000000u;
};
inline PortraitBackdrop PortraitBackdropFor(uint32_t sidebar_top, uint32_t sidebar_bottom, uint32_t accent, bool own_ends = false) {
  PortraitBackdrop backdrop{sidebar_top | 0xFF000000u, sidebar_bottom | 0xFF000000u};
  int distance = 0;
  for (const int shift : {16, 8, 0}) {
    distance += std::abs(static_cast<int>((backdrop.top >> shift) & 0xFF) -
                         static_cast<int>((backdrop.bottom >> shift) & 0xFF));
  }
  if (!own_ends && distance < 60) backdrop.bottom = MixPortraitColor(backdrop.top, accent, 45);
  return backdrop;
}

}  // namespace crescent
