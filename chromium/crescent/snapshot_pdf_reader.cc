// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/snapshot_pdf_reader.h"
#include "crescent/url_display.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/compiler_specific.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "third_party/pdfium/public/cpp/fpdf_scopers.h"
#include "third_party/pdfium/public/fpdf_catalog.h"
#include "third_party/pdfium/public/fpdf_doc.h"
#include "third_party/pdfium/public/fpdf_edit.h"
#include "third_party/pdfium/public/fpdf_progressive.h"
#include "third_party/pdfium/public/fpdf_text.h"
#include "third_party/pdfium/public/fpdfview.h"
#include "third_party/skia/include/core/SkImageInfo.h"
#include "third_party/skia/include/core/SkPixmap.h"
#include "url/gurl.h"

namespace crescent {
namespace {

void EnsureLibrary() {
  [[maybe_unused]] static const bool initialized = [] {
    FPDF_LIBRARY_CONFIG config = {};
    config.version = 2;  // no V8 isolate: a PDF's scripts never run here, and no forms are opened
    FPDF_InitLibraryWithConfig(&config);
    return true;
  }();
}

std::string Json(const base::DictValue& value) {
  std::string out;
  base::JSONWriter::Write(value, &out);
  return out;
}

std::string Refused(std::string_view code, std::string_view message) {
  base::DictValue refused;
  refused.Set("code", code);
  refused.Set("message", message);
  base::DictValue out;
  out.Set("v", 1);
  out.Set("refused", std::move(refused));
  return Json(out);
}

bool IsSpace(char16_t c) { return c == u' ' || c == u'\t' || c == 0xA0 || c == 0x2007 || c == 0x202F || (c >= 0x2000 && c <= 0x200A) || c == 0x3000; }

// Text as the writer takes it: no control characters, white space collapsed, trimmed.
std::u16string Clean(std::u16string_view text) {
  std::u16string out;
  for (char16_t c : text) {
    if (c == 0 || c == 0xFFFE || c == 0xFFFF || (c < 0x20 && c != u'\t' && c != u'\n') || (c >= 0x7F && c < 0xA0) || c == 0xAD) continue;
    if (IsSpace(c) || c == u'\n') {
      if (!out.empty() && out.back() != u' ') out.push_back(u' ');
      continue;
    }
    out.push_back(c);
  }
  while (!out.empty() && out.back() == u' ') out.pop_back();
  return out;
}

std::u16string MetaText(FPDF_DOCUMENT document, const char* tag) {
  const unsigned long bytes = FPDF_GetMetaText(document, tag, nullptr, 0);
  if (bytes <= 2 || bytes > 64 * 1024) return u"";
  std::u16string text(bytes / 2, u'\0');
  FPDF_GetMetaText(document, tag, text.data(), bytes);
  return Clean(std::u16string_view(text).substr(0, text.find(u'\0')));
}

std::u16string Language(FPDF_DOCUMENT document) {
  const unsigned long bytes = FPDFCatalog_GetLanguage(document, nullptr, 0);
  if (bytes <= 2 || bytes > 256) return u"";
  std::u16string text(bytes / 2, u'\0');
  FPDFCatalog_GetLanguage(document, reinterpret_cast<FPDF_WCHAR*>(text.data()), bytes);
  text = Clean(std::u16string_view(text).substr(0, text.find(u'\0')));
  // a language tag: letters, digits and hyphens only
  for (char16_t c : text) {
    if (!base::IsAsciiAlphaNumeric(c) && c != u'-') return u"";
  }
  return text;
}

// "D:20231105123000+01'00'" -> "2023-11-05".
std::string DayOf(const std::u16string& date) {
  std::string text = base::UTF16ToUTF8(date);
  if (text.starts_with("D:")) text = text.substr(2);
  if (text.size() < 8) return "";
  for (int i = 0; i < 8; ++i) {
    if (!base::IsAsciiDigit(text[i])) return "";
  }
  const std::string day = text.substr(0, 4) + "-" + text.substr(4, 2) + "-" + text.substr(6, 2);
  int month = 0, of_month = 0;
  if (!base::StringToInt(text.substr(4, 2), &month) || !base::StringToInt(text.substr(6, 2), &of_month) || month < 1 || month > 12 ||
      of_month < 1 || of_month > 31)
    return "";
  return day;
}

// ---- lines ----

struct Line {
  std::u16string text;
  double size = 0;      // the size most of its characters have, in points
  bool bold = false;    // most of its characters are bold
  double left = 0, right = 0, baseline = 0;
  bool hyphen = false;  // ends with a hyphen that splits a word over the break
  double column_left = 0, column_right = 0;  // the column it is in: the span of the lines of its size it overlaps
};

void AppendCodePoint(std::u16string* out, unsigned int c) {
  if (c > 0xFFFF && c <= 0x10FFFF) {
    c -= 0x10000;
    out->push_back(static_cast<char16_t>(0xD800 + (c >> 10)));
    out->push_back(static_cast<char16_t>(0xDC00 + (c & 0x3FF)));
  } else if (c <= 0xFFFF && !(c >= 0xD800 && c <= 0xDFFF)) {
    out->push_back(static_cast<char16_t>(c));
  }
}

// The page's lines, until `deadline` (a page with a huge text layer stops there; the caller refuses the file).
std::vector<Line> LinesOf(FPDF_TEXTPAGE text, base::TimeTicks deadline) {
  std::vector<Line> lines;
  const int count = FPDFText_CountChars(text);
  Line line;
  std::map<int, int> sizes;  // half points -> characters
  int bold = 0, chars = 0;
  bool started = false;
  double last_y = 0, last_size = 0;
  auto end_line = [&] {
    line.text = Clean(line.text);
    if (chars > 0 && !line.text.empty()) {
      int best = 0, most = -1;
      for (const auto& [size, n] : sizes) {
        if (n > most) {
          most = n;
          best = size;
        }
      }
      line.size = best / 2.0;
      line.bold = bold * 2 > chars;
      lines.push_back(std::move(line));
    }
    line = Line();
    sizes.clear();
    bold = chars = 0;
    started = false;
  };
  for (int i = 0; i < count; ++i) {
    if ((i & 0xFFF) == 0 && base::TimeTicks::Now() >= deadline) break;
    const unsigned int c = FPDFText_GetUnicode(text, i);
    if (c == u'\r' || c == u'\n') {
      end_line();
      continue;
    }
    if (FPDFText_IsHyphen(text, i) == 1) {  // a hyphen PDFium found at the end of a line, splitting a word
      line.hyphen = true;
      continue;
    }
    const bool space = c < 0x10000 && IsSpace(static_cast<char16_t>(c));
    double x = 0, y = 0;
    FPDFText_GetCharOrigin(text, i, &x, &y);
    const double size = FPDFText_GetFontSize(text, i);
    if (started && !space) {
      // a jump down (the next line, without a break PDFium generated) or up (another column)
      const double h = std::max(1.0, std::max(size, last_size));
      if (y < last_y - 0.7 * h || y > last_y + 1.5 * h) end_line();
    }
    if (space) {
      line.text.push_back(u' ');
      continue;
    }
    if (line.hyphen) {  // the hyphen was inside the line after all
      line.text.push_back(u'-');
      line.hyphen = false;
    }
    AppendCodePoint(&line.text, c);
    double left = 0, right = 0, bottom = 0, top = 0;
    if (FPDFText_GetCharBox(text, i, &left, &right, &bottom, &top)) {
      line.left = chars == 0 ? left : std::min(line.left, left);
      line.right = chars == 0 ? right : std::max(line.right, right);
    }
    if (!started) line.baseline = y;
    started = true;
    last_y = y;
    last_size = size;
    if (size > 0 && size < 10000) ++sizes[static_cast<int>(std::lround(size * 2))];
    if (FPDFText_GetFontWeight(text, i) >= 600) ++bold;
    ++chars;
  }
  end_line();
  return lines;
}

// "12", "Page 3", "3 of 40", "- 7 -", "iv": a page number at the top or bottom of a page.
// A front-matter page number: a well-formed roman numeral up to 100 ("xiv", not "mix" or "civil").
bool IsRomanPageNumber(const std::u16string& letters) {
  static const char16_t* const kTens[] = {u"", u"x", u"xx", u"xxx", u"xl", u"l", u"lx", u"lxx", u"lxxx", u"xc"};
  static const char16_t* const kOnes[] = {u"", u"i", u"ii", u"iii", u"iv", u"v", u"vi", u"vii", u"viii", u"ix"};
  if (letters == u"c") return true;
  for (const char16_t* tens : kTens) {
    for (const char16_t* ones : kOnes) {
      if (!letters.empty() && letters == std::u16string(tens) + ones) return true;
    }
  }
  return false;
}

bool IsPageNumber(const std::u16string& text) {
  if (text.size() > 24) return false;
  std::u16string rest = base::ToLowerASCII(text);
  bool digit = false;
  std::u16string letters;
  for (char16_t c : rest) {
    if (base::IsAsciiDigit(c)) digit = true;
    else if (base::IsAsciiAlpha(c)) letters.push_back(c);
  }
  if (!digit) return IsRomanPageNumber(letters) && letters.size() == Clean(rest).size();
  base::ReplaceSubstringsAfterOffset(&letters, 0, u"page", u"");
  base::ReplaceSubstringsAfterOffset(&letters, 0, u"of", u"");
  return letters.empty() || letters == u"p";
}

// The same running header or footer on many pages (digits are not compared: they are the page's number).
std::u16string RunningKey(const std::u16string& text) {
  std::u16string key;
  for (char16_t c : base::ToLowerASCII(text)) key.push_back(base::IsAsciiDigit(c) ? u'#' : c);
  return key;
}

bool EndsSentence(const std::u16string& text) {
  if (text.empty()) return false;
  const char16_t c = text.back();
  return c == u'.' || c == u'!' || c == u'?' || c == u':' || c == 0x3002 || c == 0xFF01 || c == 0xFF1F;
}

bool IsWide(char16_t c) { return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF); }

// An edge in 2-point steps, for comparing where lines start and end (a hostile file's coordinates can be anything).
long EdgeStep(double x) { return std::isfinite(x) ? static_cast<long>(std::clamp(x / 2, -1e9, 1e9)) : 0; }

// A paragraph that goes on over a page or column break: it doesn't end a sentence, and either the next line goes on with it (a lowercase word, or
// CJK after CJK) or the paragraph stops mid-sentence (after a lowercase word or a comma), whatever the next line starts with.
bool Continues(const std::u16string& text, const std::u16string& next) {
  if (text.empty() || next.empty() || EndsSentence(text)) return false;
  const char16_t last = text.back(), first = next.front();
  if (base::IsAsciiLower(first) || (IsWide(first) && IsWide(last))) return true;
  return base::IsAsciiLower(last) || last == u',' || last == u';';
}

void JoinLine(std::u16string* text, const Line& previous, const std::u16string& next) {
  if (next.empty()) return;
  if (previous.hyphen || text->empty()) {
    text->append(next);
    return;
  }
  if (!(IsWide(text->back()) && IsWide(next.front()))) text->push_back(u' ');
  text->append(next);
}

// A bullet or a number that starts a list item, and the text after it.
enum class Item { kNone, kBullet, kNumber };
Item ItemOf(const std::u16string& text, std::u16string* rest) {
  static const std::u16string_view kBullets = u"\u2022\u25E6\u25AA\u25CF\u25A0\u2023\u2043\u2219\u00B7\u25B8\u2013-*";
  if (text.size() >= 2 && kBullets.find(text[0]) != std::u16string_view::npos && text[1] == u' ') {
    *rest = text.substr(2);
    return Item::kBullet;
  }
  size_t i = 0;
  const bool open = !text.empty() && text[0] == u'(';
  if (open) ++i;
  const size_t start = i;
  while (i < text.size() && i - start < 3 && base::IsAsciiDigit(text[i])) ++i;
  if (i == start && i < text.size() && base::IsAsciiLower(text[i]) && i + 1 < text.size() && (text[i + 1] == u')' || text[i + 1] == u'.')) ++i;
  if (i == start || i + 1 >= text.size()) return Item::kNone;
  if (!((text[i] == u'.' && !open) || text[i] == u')') || text[i + 1] != u' ') return Item::kNone;
  *rest = text.substr(i + 2);
  return rest->empty() ? Item::kNone : Item::kNumber;
}

// ---- what is on a page besides text ----

struct Objects {
  double image_area = 0;
  int paths = 0;
  int budget = 100000;  // objects looked at on the page, nested forms included: a hostile file can't make the count run on
};
void CountObjects(FPDF_PAGEOBJECT object, int depth, Objects* objects) {
  if (--objects->budget < 0) return;
  const int type = FPDFPageObj_GetType(object);
  if (type == FPDF_PAGEOBJ_IMAGE) {
    float left = 0, bottom = 0, right = 0, top = 0;
    if (FPDFPageObj_GetBounds(object, &left, &bottom, &right, &top)) objects->image_area += std::max(0.f, right - left) * std::max(0.f, top - bottom);
  } else if (type == FPDF_PAGEOBJ_PATH) {
    ++objects->paths;
  } else if (type == FPDF_PAGEOBJ_FORM && depth < 4) {
    const int count = FPDFFormObj_CountObjects(object);
    for (int i = 0; i < count && i < 20000 && objects->budget > 0; ++i) {
      if (FPDF_PAGEOBJECT child = FPDFFormObj_GetObject(object, static_cast<unsigned long>(i))) CountObjects(child, depth + 1, objects);
    }
  }
}
// A page whose figures, charts or tables its text loses: pictures over an eighth of it, or many drawn shapes (a chart, a ruled table).
bool HasFigures(FPDF_PAGE page) {
  Objects objects;
  const int count = FPDFPage_CountObjects(page);
  for (int i = 0; i < count && i < 20000 && objects.budget > 0; ++i) {
    if (FPDF_PAGEOBJECT object = FPDFPage_GetObject(page, i)) CountObjects(object, 0, &objects);
  }
  const double area = static_cast<double>(FPDF_GetPageWidthF(page)) * FPDF_GetPageHeightF(page);
  return (area > 0 && objects.image_area / area >= 0.12) || objects.paths >= 30;
}

// PDFium asks this while it draws: a page that takes too long stops at the deadline.
struct Pause : IFSDK_PAUSE {
  base::TimeTicks deadline;
};
FPDF_BOOL PauseWhenLate(IFSDK_PAUSE* self) { return base::TimeTicks::Now() >= static_cast<Pause*>(self)->deadline; }

// The page drawn `width` pixels wide (narrower when that would be over 2400 tall), white behind it; nothing when it isn't done by `deadline`.
SkBitmap Render(FPDF_DOCUMENT document, int index, int width, base::TimeTicks deadline) {
  ScopedFPDFPage page(FPDF_LoadPage(document, index));
  if (!page) return SkBitmap();
  const double w = FPDF_GetPageWidthF(page.get()), h = FPDF_GetPageHeightF(page.get());
  if (!(w >= 1 && h >= 1) || !std::isfinite(w) || !std::isfinite(h)) return SkBitmap();
  // In floating point and clamped before it becomes an int, so an extreme page size (a MediaBox of 1e20) can't overflow.
  const double tall = h * width / w;
  int pw = width, ph = 2400;
  if (tall > 2400) pw = static_cast<int>(std::clamp(std::round(w * 2400 / h), 1.0, static_cast<double>(width)));
  else ph = static_cast<int>(std::clamp(std::round(tall), 1.0, 2400.0));
  ScopedFPDFBitmap bitmap(FPDFBitmap_CreateEx(pw, ph, FPDFBitmap_BGRA, nullptr, 0));
  if (!bitmap) return SkBitmap();
  FPDFBitmap_FillRect(bitmap.get(), 0, 0, pw, ph, 0xFFFFFFFF);
  Pause pause;
  pause.version = 1;
  pause.NeedToPauseNow = &PauseWhenLate;
  pause.user = nullptr;
  pause.deadline = deadline;
  int status = FPDF_RenderPageBitmap_Start(bitmap.get(), page.get(), 0, 0, pw, ph, 0, FPDF_ANNOT, &pause);
  while (status == FPDF_RENDER_TOBECONTINUED && base::TimeTicks::Now() < deadline) status = FPDF_RenderPage_Continue(page.get(), &pause);
  FPDF_RenderPage_Close(page.get());
  if (status != FPDF_RENDER_DONE) return SkBitmap();
  const SkImageInfo source_info = SkImageInfo::Make(pw, ph, kBGRA_8888_SkColorType, kOpaque_SkAlphaType);
  const SkPixmap source(source_info, FPDFBitmap_GetBuffer(bitmap.get()), static_cast<size_t>(FPDFBitmap_GetStride(bitmap.get())));
  SkBitmap out;
  if (!out.tryAllocPixels(SkImageInfo::MakeN32(pw, ph, kOpaque_SkAlphaType)) || !out.writePixels(source)) return SkBitmap();
  return out;
}

base::DictValue Element(std::string_view tag, base::ListValue children) {
  base::DictValue element;
  element.Set("t", tag);
  element.Set("c", std::move(children));
  return element;
}
base::DictValue TextElement(std::string_view tag, const std::u16string& text) {
  base::ListValue children;
  children.Append(base::UTF16ToUTF8(text));
  return Element(tag, std::move(children));
}
base::DictValue PagePicture(const std::string& id, int page, bool caption) {
  base::DictValue img;
  img.Set("t", "img");
  img.Set("src", id);
  img.Set("alt", "Page " + base::NumberToString(page));
  base::ListValue children;
  children.Append(std::move(img));
  if (caption) children.Append(TextElement("figcaption", u"Page " + base::NumberToString16(page)));
  return Element("figure", std::move(children));
}

// ---- the blocks ----

struct Block {
  enum Kind { kHeading, kParagraph, kBullet, kNumber, kShot } kind = kParagraph;
  std::u16string text;
  double size = 0;
  int page = 0;
};

bool SameText(const std::u16string& a, const std::u16string& b) {
  return base::ToLowerASCII(Clean(a)) == base::ToLowerASCII(Clean(b));
}

}  // namespace

SnapshotPdfRead ReadSnapshotPdf(base::span<const uint8_t> pdf, const std::string& url, const std::string& title, int64_t captured_ms) {
  SnapshotPdfRead read;
  if (pdf.size() > kSnapshotPdfMaxBytes) {
    read.json = Refused("pdf-large", "This PDF is too large to save a small copy of.");
    return read;
  }
  EnsureLibrary();
  ScopedFPDFDocument document(FPDF_LoadMemDocument64(pdf.data(), pdf.size(), nullptr));
  if (!document) {
    read.json = FPDF_GetLastError() == FPDF_ERR_PASSWORD ? Refused("pdf-locked", "PDFs with a password can't be saved yet.")
                                                          : Refused("error", "This PDF couldn't be read.");
    return read;
  }
  const int count = FPDF_GetPageCount(document.get());
  if (count <= 0) {
    read.json = Refused("empty", "There's nothing in this PDF to save.");
    return read;
  }
  if (count > kSnapshotPdfMaxPages) {
    read.json = Refused("pdf-large", "This PDF is too large to save a small copy of.");
    return read;
  }
  const int shown = std::min(count, kSnapshotPdfShownPages);
  // A file that takes too long to read is refused before the browser stops waiting (it waits 60 s for the whole snapshot), so this process ends.
  const base::TimeTicks deadline = base::TimeTicks::Now() + kSnapshotPdfReadTime;
  auto too_slow = [&] {
    if (base::TimeTicks::Now() < deadline) return false;
    read.images.clear();
    read.json = Refused("pdf-slow", "This PDF took too long to read.");
    return true;
  };

  // The text, page by page; and which pages have figures.
  std::vector<std::vector<Line>> pages(static_cast<size_t>(shown));
  std::vector<bool> figures(static_cast<size_t>(shown), false);
  std::vector<double> heights(static_cast<size_t>(shown), 0);
  for (int i = 0; i < shown; ++i) {
    if (too_slow()) return read;
    ScopedFPDFPage page(FPDF_LoadPage(document.get(), i));
    if (!page) continue;
    heights[static_cast<size_t>(i)] = FPDF_GetPageHeightF(page.get());
    ScopedFPDFTextPage text(FPDFText_LoadPage(page.get()));
    if (text) pages[static_cast<size_t>(i)] = LinesOf(text.get(), deadline);
    figures[static_cast<size_t>(i)] = HasFigures(page.get());
  }

  base::ListValue notes;
  base::ListValue blocks;
  // A PDF without text (a scan): only its pages as pictures, up to ten.
  const int probe = std::min(shown, 5);
  size_t probed = 0;
  for (int i = 0; i < probe; ++i) {
    for (const Line& line : pages[static_cast<size_t>(i)]) {
      for (char16_t c : line.text) probed += c != u' ';
    }
  }
  const bool scanned = probed < static_cast<size_t>(50 * probe);

  std::u16string chosen_title = MetaText(document.get(), "Title");
  if (base::StartsWith(chosen_title, u"Microsoft Word - ")) chosen_title = chosen_title.substr(17);
  {
    const std::u16string lower = base::ToLowerASCII(chosen_title);
    for (const char16_t* suffix : {u".doc", u".docx", u".pdf", u".indd", u".tex", u".dvi", u".odt", u".pages", u".ppt", u".pptx"}) {
      if (base::EndsWith(lower, suffix)) chosen_title.clear();
    }
    if (lower == u"untitled" || lower == u"title" || lower.size() > 1000) chosen_title.clear();
  }

  if (scanned) {
    if (count > kSnapshotPdfScannedPages) {
      read.json = Refused("pdf-scanned", "This scanned PDF is too long to save.");
      return read;
    }
    notes.Append("images-only");
    for (int i = 0; i < count; ++i) {
      if (too_slow()) return read;
      SkBitmap bitmap = Render(document.get(), i, kSnapshotPdfPageWidth, deadline);
      if (bitmap.drawsNothing()) continue;
      const std::string id = "p" + base::NumberToString(i + 1);
      read.images.push_back({id, std::move(bitmap), /*graphic=*/false});
      blocks.Append(PagePicture(id, i + 1, true));
    }
    if (blocks.empty()) {
      read.json = Refused("error", "This PDF couldn't be read.");
      return read;
    }
  } else {
    // Running headers and footers: a short line in the top or bottom margin (the outer 8% of the page) that is a page number, or that many pages
    // repeat there (digits aside: they are the page's number).
    auto in_margin = [&](const Line& line, size_t page) {
      const double h = heights[page];
      return h > 0 && line.text.size() <= 100 && (line.baseline > 0.92 * h || line.baseline < 0.08 * h);
    };
    std::map<std::u16string, int> running;
    for (size_t i = 0; i < pages.size(); ++i) {
      std::set<std::u16string> keys;
      for (const Line& line : pages[i]) {
        if (in_margin(line, i)) keys.insert(RunningKey(line.text));
      }
      for (const auto& key : keys) ++running[key];
    }
    const int repeated = std::max(3, (shown + 1) / 2);
    for (size_t i = 0; i < pages.size(); ++i) {
      std::vector<Line> kept;
      for (Line& line : pages[i]) {
        if (in_margin(line, i) && (IsPageNumber(line.text) || (shown >= 3 && running[RunningKey(line.text)] >= repeated))) continue;
        kept.push_back(std::move(line));
      }
      pages[i] = std::move(kept);
    }
    // The body's size: the size most of the text has.
    std::map<int, size_t> weight;
    for (const auto& lines : pages) {
      for (const Line& line : lines) weight[static_cast<int>(std::lround(line.size * 2))] += line.text.size();
    }
    double body = 0;
    size_t most = 0;
    for (const auto& [size, n] : weight) {
      if (n > most) {
        most = n;
        body = size / 2.0;
      }
    }
    auto heading = [&](const Line& line) {
      if (line.text.size() > 160 || body <= 0) return false;
      if (line.size >= body * 1.18) return true;
      return line.bold && line.size >= body * 0.98 && line.text.size() <= 80 && !EndsSentence(line.text) && !base::IsAsciiLower(line.text.front());
    };

    std::vector<Block> found;
    const Line* previous = nullptr;  // the line the last paragraph or item ended with
    std::optional<size_t> open;      // the paragraph or item that line is in (a page picture after it leaves it open)
    int pictures = 0;
    for (int i = 0; i < shown; ++i) {
      if (too_slow()) return read;
      auto& lines = pages[static_cast<size_t>(i)];
      // Each line's column: among the lines of its size it overlaps across, the left and right edges most of them share (one column of a
      // two-column page; a line that spans both columns doesn't widen it). Edges are compared in 2-point steps.
      for (Line& line : lines) {
        line.column_left = line.left;
        line.column_right = line.right;
        if (lines.size() > 3000) continue;  // a page of that many lines is not a page of columns
        std::map<long, std::pair<int, double>> lefts, rights;  // step -> lines, the outermost edge in it
        for (const Line& other : lines) {
          const double size = std::max(line.size, other.size);
          if (std::abs(line.size - other.size) > 0.15 * size || other.right <= line.left || other.left >= line.right) continue;
          auto& l = lefts[EdgeStep(other.left)];
          l.second = l.first++ == 0 ? other.left : std::min(l.second, other.left);
          auto& r = rights[EdgeStep(other.right)];
          r.second = r.first++ == 0 ? other.right : std::max(r.second, other.right);
        }
        int shared = 0;
        for (const auto& [step, edge] : lefts) {
          if (edge.first > shared) {  // ties: the leftmost
            shared = edge.first;
            line.column_left = edge.second;
          }
        }
        shared = 0;
        for (const auto& [step, edge] : rights) {
          if (edge.first >= shared) {  // ties: the rightmost
            shared = edge.first;
            line.column_right = edge.second;
          }
        }
      }
      auto reaches = [](const Line& line, double slack) {
        return line.right >= line.column_right - slack * std::max(1.0, line.column_right - line.column_left);
      };
      // Justified text (most lines reach their column's right edge): there a short line that ends a sentence ends its paragraph. In ragged text
      // it doesn't.
      int full = 0;
      for (const Line& line : lines) full += reaches(line, 0.05);
      const bool justified = lines.size() >= 4 && full * 10 >= static_cast<int>(lines.size()) * 6;
      for (const Line& line : lines) {
        if (heading(line)) {
          if (!found.empty() && found.back().kind == Block::kHeading && found.back().page == i + 1 && std::abs(found.back().size - line.size) < 0.6 && previous &&
              previous->baseline - line.baseline > 0 && previous->baseline - line.baseline <= 2.2 * line.size) {
            JoinLine(&found.back().text, *previous, line.text);
          } else {
            found.push_back({Block::kHeading, line.text, line.size, i + 1});
          }
          previous = &line;
          open.reset();
          continue;
        }
        std::u16string rest;
        const Item item = ItemOf(line.text, &rest);
        if (item != Item::kNone) {
          found.push_back({item == Item::kBullet ? Block::kBullet : Block::kNumber, rest, line.size, i + 1});
          previous = &line;
          open = found.size() - 1;
          continue;
        }
        bool joins = false;
        if (previous && open) {
          const Block& block = found[*open];
          const double gap = previous->baseline - line.baseline;
          const double size = std::max(line.size, previous->size);
          const bool same_size = std::abs(line.size - previous->size) <= 0.15 * size;
          const bool moved = block.page != i + 1 || gap <= 0;  // a new page or a new column
          if (moved) {
            joins = same_size && Continues(block.text, line.text);
          } else {
            const bool short_line = justified && !reaches(*previous, 0.15);
            const bool indented = line.left > previous->left + 1.5 * size;
            joins = same_size && gap <= 1.8 * size && !(EndsSentence(previous->text) && (short_line || indented));
          }
        }
        if (joins) {
          JoinLine(&found[*open].text, *previous, line.text);
        } else {
          found.push_back({Block::kParagraph, line.text, line.size, i + 1});
          open = found.size() - 1;
        }
        previous = &line;
      }
      // a picture of the page, after its text, when its figures or tables would otherwise be lost (page 1 is the cover)
      if (i > 0 && figures[static_cast<size_t>(i)] && pictures < kSnapshotPdfPagePictures) {
        SkBitmap bitmap = Render(document.get(), i, kSnapshotPdfPageWidth, deadline);
        if (!bitmap.drawsNothing()) {
          const std::string id = "p" + base::NumberToString(i + 1);
          read.images.push_back({id, std::move(bitmap), /*graphic=*/true});
          found.push_back({Block::kShot, u"", 0, i + 1});
          ++pictures;
        }
      }
    }

    // The title: the file's own, else the largest heading of page 1, else the tab's.
    if (chosen_title.empty()) {
      const Block* largest = nullptr;
      for (const Block& b : found) {
        if (b.page != 1) break;
        if (b.kind == Block::kHeading && (!largest || b.size > largest->size)) largest = &b;
      }
      if (largest) chosen_title = largest->text;
    }
    // a first heading that is the title is not written twice
    for (auto it = found.begin(); it != found.end() && it->page == 1; ++it) {
      if (it->kind != Block::kHeading) break;
      if (SameText(it->text, chosen_title)) {
        found.erase(it);
        break;
      }
    }
    // Heading levels by size: the largest h2, then h3, then h4 (the title is the h1).
    std::set<int, std::greater<int>> heading_sizes;
    for (const Block& b : found) {
      if (b.kind == Block::kHeading) heading_sizes.insert(static_cast<int>(std::lround(b.size * 2)));
    }
    auto level = [&](double size) {
      int rank = 0;
      for (int s : heading_sizes) {
        if (s == static_cast<int>(std::lround(size * 2))) break;
        ++rank;
      }
      return std::min(4, 2 + rank);
    };

    // The cover: page 1, 600 pixels wide.
    if (SkBitmap cover = Render(document.get(), 0, kSnapshotPdfCoverWidth, deadline); !cover.drawsNothing()) {
      read.images.push_back({"cover", std::move(cover), /*graphic=*/true});
      blocks.Append(PagePicture("cover", 1, false));
    }
    if (too_slow()) return read;
    for (size_t k = 0; k < found.size(); ++k) {
      const Block& b = found[k];
      switch (b.kind) {
        case Block::kHeading:
          blocks.Append(TextElement("h" + base::NumberToString(level(b.size)), b.text));
          break;
        case Block::kParagraph:
          blocks.Append(TextElement("p", b.text));
          break;
        case Block::kBullet:
        case Block::kNumber: {
          base::ListValue items;
          size_t j = k;
          for (; j < found.size() && found[j].kind == b.kind; ++j) items.Append(TextElement("li", found[j].text));
          blocks.Append(Element(b.kind == Block::kBullet ? "ul" : "ol", std::move(items)));
          k = j - 1;
          break;
        }
        case Block::kShot: {
          base::DictValue shot;
          shot.Set("t", "shot");
          shot.Set("src", "p" + base::NumberToString(b.page));
          shot.Set("kind", "pdf");
          shot.Set("alt", "Page " + base::NumberToString(b.page));
          GURL page_url(url);
          if (page_url.is_valid()) {
            GURL::Replacements replacements;
            const std::string ref = "page=" + base::NumberToString(b.page);
            replacements.SetRefStr(ref);
            shot.Set("href", DisplaySpec(WithoutUserInfo(page_url).ReplaceComponents(replacements)));
          }
          blocks.Append(std::move(shot));
          break;
        }
      }
    }
    if (count > shown) notes.Append("pages:" + base::NumberToString(shown) + ":" + base::NumberToString(count));
    if (blocks.empty()) {
      read.json = Refused("empty", "There's nothing in this PDF to save.");
      return read;
    }
  }

  if (chosen_title.empty()) chosen_title = Clean(base::UTF8ToUTF16(title));
  if (chosen_title.empty()) {
    const GURL parsed(url);
    const std::string name = parsed.is_valid() ? parsed.ExtractFileName() : std::string();
    chosen_title = base::UTF8ToUTF16(name);
  }
  base::DictValue out;
  out.Set("v", 1);
  out.Set("mode", "page");
  out.Set("url", url);
  out.Set("title", base::UTF16ToUTF8(chosen_title));
  if (const std::u16string author = MetaText(document.get(), "Author"); !author.empty() && author.size() <= 200) out.Set("byline", base::UTF16ToUTF8(author));
  if (const std::string day = DayOf(MetaText(document.get(), "CreationDate")); !day.empty()) out.Set("published", day);
  out.Set("capturedAt", 0);  // a placeholder: base::Value has no 64-bit integer, and the writer takes integers only
  if (const std::u16string lang = Language(document.get()); !lang.empty()) out.Set("lang", base::UTF16ToUTF8(lang));
  if (!notes.empty()) out.Set("notes", std::move(notes));
  out.Set("blocks", std::move(blocks));
  read.json = Json(out);
  // the key can't occur anywhere else unescaped: inside a string its quotes are written \"
  const size_t at = read.json.find("\"capturedAt\":0");
  if (at != std::string::npos) read.json.replace(at, 14, "\"capturedAt\":" + base::NumberToString(captured_ms));
  return read;
}

}  // namespace crescent
