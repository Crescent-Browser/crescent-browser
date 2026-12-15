// Copyright 2026 Crescent Authors. MIT License.
// Snapshots on the desktop: the rules of crescent/snapshot_policy.h, checked without a browser.
#include <iostream>
#include <string>

#include "base/check.h"
#include "base/check_op.h"
#include "crescent/snapshot_policy.h"
#include "url/gurl.h"

namespace {

int g_checks = 0;
#define EXPECT(x)          \
  do {                     \
    ++g_checks;            \
    CHECK(x) << #x;        \
  } while (0)

void Addresses() {
  const std::string id = "0123456789abcdef0123456789abcdef";
  EXPECT(crescent::IsSnapshotId(id));
  EXPECT(!crescent::IsSnapshotId("0123456789ABCDEF0123456789abcdef"));
  EXPECT(!crescent::IsSnapshotId(id.substr(1)));
  EXPECT(!crescent::IsSnapshotId(id + "0"));
  EXPECT(!crescent::IsSnapshotId("../../etc/passwd/0123456789abcdef"));
  EXPECT(crescent::SnapshotViewerURL(id).spec() == "chrome://crescent-snapshot-viewer/" + id);
  EXPECT(crescent::SnapshotFileURL(id).spec() == "chrome-untrusted://crescent-snapshot/" + id);
  EXPECT(crescent::SnapshotIdOf(crescent::SnapshotViewerURL(id)) == id);
  EXPECT(crescent::SnapshotIdOf(GURL("chrome://crescent-snapshot-viewer/" + id + "?x#y")) == id);
  EXPECT(!crescent::SnapshotIdOf(GURL("chrome://crescent-snapshot-viewer/")));
  EXPECT(!crescent::SnapshotIdOf(GURL("chrome://crescent-snapshot-viewer/viewer.js")));
  EXPECT(!crescent::SnapshotIdOf(GURL("chrome://crescent-start/" + id)));
  EXPECT(!crescent::SnapshotIdOf(GURL("https://crescent-snapshot-viewer/" + id)));
  EXPECT(!crescent::SnapshotIdOf(crescent::SnapshotFileURL(id)));
  EXPECT(crescent::IsSnapshotURL(crescent::SnapshotViewerURL(id)));
  const GURL live("https://example.com/a?b=1&c=2#d");
  const GURL with_live = crescent::SnapshotViewerURL(id, live);
  EXPECT(crescent::SnapshotIdOf(with_live) == id);
  EXPECT(crescent::SnapshotLiveURLOf(with_live) == live);
  EXPECT(crescent::SnapshotViewerURL(id, GURL("javascript:alert(1)")) == crescent::SnapshotViewerURL(id));
  EXPECT(!crescent::SnapshotLiveURLOf(GURL("chrome://crescent-snapshot-viewer/" + id + "?live=javascript%3Aalert(1)")).is_valid());
  EXPECT(!crescent::SnapshotLiveURLOf(crescent::SnapshotViewerURL(id)).is_valid());
  EXPECT(!crescent::SnapshotLiveURLOf(GURL("https://example.com/?live=https%3A%2F%2Fx.example%2F")).is_valid());
  // A user name or password is not carried into a snapshot tab's address, nor out of one stored by an earlier build.
  EXPECT(crescent::SnapshotViewerURL(id, GURL("https://alice:hunter2@example.com/a?b=1")) ==
         crescent::SnapshotViewerURL(id, GURL("https://example.com/a?b=1")));
  EXPECT(crescent::SnapshotLiveURLOf(GURL("chrome://crescent-snapshot-viewer/" + id + "?live=https%3A%2F%2Falice%3Ahunter2%40example.com%2Fa")) ==
         GURL("https://example.com/a"));
  EXPECT(crescent::SnapshotIdOfPath(id) == id);
  EXPECT(crescent::SnapshotIdOfPath(id + "?v=1") == id);
  EXPECT(!crescent::SnapshotIdOfPath("viewer.html"));
  EXPECT(!crescent::SnapshotIdOfPath(""));
}

void Refusals() {
  crescent::SnapshotPageState page;
  page.url = GURL("https://example.com/a");
  page.mime_type = "text/html";
  EXPECT(crescent::SnapshotRefusal(page).empty());
  page.mime_type = "";
  EXPECT(crescent::SnapshotRefusal(page).empty());
  auto refused = [&](auto change, std::u16string want) {
    crescent::SnapshotPageState p = page;
    change(p);
    EXPECT(crescent::SnapshotRefusal(p) == want);
  };
  refused([](auto& p) { p.off_the_record = true; }, u"Snapshots aren't kept for private windows.");
  refused([](auto& p) { p.screenshots_disabled = true; }, u"Your organization doesn't allow snapshots.");
  refused([](auto& p) { p.url = GURL("file:///tmp/a.html"); }, u"Local files can't be saved yet.");
  refused([](auto& p) { p.url = GURL("chrome://settings"); }, u"Browser pages can't be saved.");
  refused([](auto& p) { p.url = GURL("about:blank"); }, u"Browser pages can't be saved.");
  refused([](auto& p) { p.url = crescent::SnapshotViewerURL("0123456789abcdef0123456789abcdef"); }, u"This is a snapshot already.");
  refused([](auto& p) { p.error_page = true; }, u"This page didn't load.");
  refused([](auto& p) { p.crashed = true; }, u"This page didn't load.");
  refused([](auto& p) { p.loading = true; }, u"Wait for the page to finish loading.");
  refused([](auto& p) { p.mime_type = "video/mp4"; }, u"Video and audio files are too big to save.");
  refused([](auto& p) { p.mime_type = "audio/mpeg"; }, u"Video and audio files are too big to save.");
  refused([](auto& p) { p.mime_type = "image/svg+xml"; }, u"Drawings can't be saved yet.");
  refused([](auto& p) { p.mime_type = "application/rss+xml"; }, u"A feed, not a page.");
  refused([](auto& p) { p.mime_type = "application/zip"; }, u"This is a download, not a page.");
  for (const char* mime : {"text/plain", "application/json", "text/xml", "application/xhtml+xml", "application/pdf", "image/png", "image/jpeg", "image/webp"}) {
    crescent::SnapshotPageState p = page;
    p.mime_type = mime;
    EXPECT(crescent::SnapshotRefusal(p).empty());
  }
  EXPECT(crescent::SnapshotRefusalText("feed") == u"This is a feed. Open one post to save it.");
  EXPECT(crescent::SnapshotRefusalText("no-article") == u"No article found on this page.");
  EXPECT(crescent::SnapshotRefusalText("whatever") == u"This page couldn't be read.");
  // PDFs (section 2): the reader's refusals, and its limits
  EXPECT(crescent::SnapshotRefusalText("pdf-large") == u"This PDF is too large to save a small copy of.");
  EXPECT(crescent::SnapshotRefusalText("pdf-locked") == u"PDFs with a password can't be saved yet.");
  EXPECT(crescent::SnapshotRefusalText("pdf-slow") == u"This PDF took too long to read.");
  // What comes back from the PDF reader's process
  EXPECT(crescent::SnapshotPdfReplyImageFits("cover", 600, 776));
  EXPECT(crescent::SnapshotPdfReplyImageFits("p1", 1000, 1294) && crescent::SnapshotPdfReplyImageFits("p50", 1000, 2400));
  EXPECT(!crescent::SnapshotPdfReplyImageFits("p3", 1001, 100) && !crescent::SnapshotPdfReplyImageFits("p3", 1000, 2401));
  EXPECT(!crescent::SnapshotPdfReplyImageFits("p3", 0, 100) && !crescent::SnapshotPdfReplyImageFits("p3", 65536, 65536));
  EXPECT(!crescent::SnapshotPdfReplyImageFits("cover", 1000, 1294) && !crescent::SnapshotPdfReplyImageFits("p51", 1000, 1294));
  EXPECT(!crescent::SnapshotPdfReplyImageFits("p", 10, 10) && !crescent::SnapshotPdfReplyImageFits("p01", 10, 10) &&
         !crescent::SnapshotPdfReplyImageFits("p1000", 10, 10) && !crescent::SnapshotPdfReplyImageFits("x\"><", 10, 10) &&
         !crescent::SnapshotPdfReplyImageFits("", 10, 10));
  EXPECT(crescent::SnapshotRefusalText("pdf-scanned") == u"This scanned PDF is too long to save.");
  EXPECT(crescent::SnapshotRefusalText("image-large") == u"This picture is too large to save a small copy of.");
  EXPECT(crescent::kSnapshotPdfLimitBytes == 200u * 1024 * 1024 && crescent::kSnapshotPdfLimitPages == 1000);
  EXPECT(crescent::SnapshotWriteErrorText("TOO_LARGE") == u"This page is too large to save a small copy of.");
}

void Space() {
  using crescent::SnapshotFits;
  using crescent::SnapshotSpace;
  const int64_t gb = int64_t{1000} * 1000 * 1000;
  EXPECT(crescent::SnapshotLimitBytes(20) == 20 * gb);
  EXPECT(crescent::SnapshotLimitBytes(0) == -1);
  EXPECT(crescent::IsSnapshotLimitChoice(20) && crescent::IsSnapshotLimitChoice(0) && !crescent::IsSnapshotLimitChoice(7));
  EXPECT(SnapshotFits(0, 5'000'000, 20 * gb, 100 * gb) == SnapshotSpace::kFits);
  EXPECT(SnapshotFits(20 * gb - 1'000'000, 5'000'000, 20 * gb, 100 * gb) == SnapshotSpace::kOverLimit);
  EXPECT(SnapshotFits(20 * gb, 5'000'000, -1, 100 * gb) == SnapshotSpace::kFits);
  EXPECT(SnapshotFits(0, 5'000'000, -1, 5 * gb + 4'000'000) == SnapshotSpace::kDiskLow);
  EXPECT(SnapshotFits(0, 5'000'000, -1, 5 * gb + 5'000'000) == SnapshotSpace::kFits);
  EXPECT(SnapshotFits(0, 5'000'000, -1, -1) == SnapshotSpace::kDiskUnknown);  // unknown free space: the floor can't be promised
  EXPECT(SnapshotFits(20 * gb, 5'000'000, 20 * gb, -1) == SnapshotSpace::kOverLimit);
  EXPECT(!crescent::SnapshotSpaceText(SnapshotSpace::kDiskUnknown).empty());
  EXPECT(crescent::SnapshotCapturedMs("2026-11-25T21:12:03Z") == 1795641123000);
  EXPECT(crescent::SnapshotCapturedMs("1970-01-01T00:00:00Z") == 0);
  EXPECT(!crescent::SnapshotCapturedMs("2026-02-30T00:00:00Z"));
  EXPECT(!crescent::SnapshotCapturedMs("2026-11-25 21:12:03Z"));
  EXPECT(!crescent::SnapshotCapturedMs("2026-11-25T21:12:03"));
  EXPECT(!crescent::SnapshotCapturedMs(""));
  EXPECT(crescent::SnapshotBytesText(999) == "999 bytes");
  EXPECT(crescent::SnapshotBytesText(820'400) == "820 KB");
  EXPECT(crescent::SnapshotBytesText(4'240'000) == "4.2 MB");
  EXPECT(crescent::SnapshotBytesText(13 * gb / 10) == "1.3 GB");
}

void Pictures() {
  auto png = [](uint32_t width, uint32_t height) {
    std::string s("\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16);
    for (uint32_t v : {width, height})
      for (int shift = 24; shift >= 0; shift -= 8) s.push_back(static_cast<char>(v >> shift));
    return s;
  };
  const auto size = crescent::SnapshotPngSize(png(2000, 24000));
  EXPECT(size && size->width == 2000 && size->height == 24000);
  EXPECT(!crescent::SnapshotPngSize(png(0, 10)) && !crescent::SnapshotPngSize(png(10, 0)));
  EXPECT(!crescent::SnapshotPngSize(png(10, 10).substr(0, 23)) && !crescent::SnapshotPngSize("GIF89a, long enough to hold a header"));
  crescent::SnapshotPictureBudget budget;
  // Held at the writer's width.
  const auto wide = budget.Take({2000, 6000});
  EXPECT(wide && wide->width == 1000 && wide->height == 3000);
  const auto narrow = budget.Take({400, 300});
  EXPECT(narrow && narrow->width == 400 && narrow->height == 300);
  // Larger than the writer takes: never decoded, and it uses no budget.
  EXPECT(!budget.Take({2000, 25001}) && !budget.Take({65536, 65536}) && !budget.Take({0, 5}) && !budget.Take({5, -1}));
  // All together at most the held limit: 3,120,000 pixels so far, then twelve of 8,000,000, no thirteenth.
  int taken = 0;
  while (budget.Take({1000, 8000})) ++taken;
  EXPECT(taken == 12);
  EXPECT(budget.Take({800, 1000}));  // a smaller one still fits
  int64_t pixels = 3'120'000 + 12 * 8'000'000 + 800'000;
  while (budget.Take({1000, 10})) pixels += 10'000;
  EXPECT(pixels <= crescent::kSnapshotHeldPixels && pixels > crescent::kSnapshotHeldPixels - 10'000);
}

void Index() {
  crescent::SnapshotEntry a{"0123456789abcdef0123456789abcdef", "https://example.com/a", "A \"page\"", "Example", "reader", 1764151200000, 4'200'000};
  crescent::SnapshotEntry b{"fedcba9876543210fedcba9876543210", "https://example.org/", "B", "", "page", 1, 12};
  const std::string text = crescent::SnapshotIndexText({a, b});
  const auto back = crescent::ParseSnapshotIndex(text);
  EXPECT(back.size() == 2 && back[0] == a && back[1] == b);
  EXPECT(crescent::SnapshotBytesUsed(back) == 4'200'012);
  EXPECT(crescent::ParseSnapshotIndex("").empty());
  EXPECT(crescent::ParseSnapshotIndex("not json").empty());
  const auto stored = crescent::ParseSnapshotIndex(
      R"({"v":1,"snapshots":[{"id":"0123456789abcdef0123456789abcdef","url":"https://alice:hunter2@example.com/a#b"},)"
      R"({"id":"fedcba9876543210fedcba9876543210","url":"http://bob@example.org/"}]})");
  EXPECT(stored.size() == 2 && stored[0].url == "https://example.com/a#b" && stored[1].url == "http://example.org/");
  // a bad id, a repeated id and a mode that isn't known
  const auto odd = crescent::ParseSnapshotIndex(
      R"({"v":1,"snapshots":[{"id":"../x"},{"id":"0123456789abcdef0123456789abcdef","mode":"x","bytes":"7"},{"id":"0123456789abcdef0123456789abcdef"}]})");
  EXPECT(odd.size() == 1 && odd[0].mode == "page" && odd[0].bytes == 7);
}

}  // namespace

int main() {
  Addresses();
  Refusals();
  Space();
  Pictures();
  Index();
  std::cout << "SNAPSHOT_POLICY_PASS\n" << g_checks << " checks, 0 failures\n";
  return 0;
}
