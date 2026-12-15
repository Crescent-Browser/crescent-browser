// Copyright 2026 Crescent Authors. MIT License.
// The snapshot PDF reader (crescent/snapshot_pdf_reader.h) on PDFs this test makes with PDFium: headings, paragraphs and lists from the text, running
// headers and page numbers left out, a picture of a page with a table, the first 50 pages of a long PDF, a short scan as pictures, and the refusals.
// Every result goes through the shared writer.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "base/compiler_specific.h"
#include "base/json/json_reader.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "crescent/snapshot_pdf_reader.h"
#include "third_party/pdfium/public/cpp/fpdf_scopers.h"
#include "third_party/pdfium/public/fpdf_edit.h"
#include "third_party/pdfium/public/fpdf_save.h"
#include "third_party/pdfium/public/fpdfview.h"
#include "third_party/skia/include/core/SkBitmap.h"

#include <native/core/snapshot/snapshot.h>

namespace snapshot = crescent::snapshot;

namespace {

int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

constexpr int64_t kNow = 1800000000000;

// ---- making PDFs ----

struct Collected : FPDF_FILEWRITE {
  std::string bytes;
};
int WriteBlockTo(FPDF_FILEWRITE* self, const void* data, unsigned long size) {
  static_cast<Collected*>(self)->bytes.append(UNSAFE_BUFFERS(std::string_view(static_cast<const char*>(data), size)));
  return 1;
}

class Maker {
 public:
  Maker() : document_(FPDF_CreateNewDocument()) {}
  void Page(double width = 612, double height = 792) {
    Close();
    page_.reset(FPDFPage_New(document_.get(), FPDF_GetPageCount(document_.get()), width, height));
  }
  // `y` is the baseline from the bottom, in points.
  void Text(double x, double y, float size, const std::string& text, bool bold = false) {
    FPDF_PAGEOBJECT object = FPDFPageObj_NewTextObj(document_.get(), bold ? "Helvetica-Bold" : "Helvetica", size);
    std::u16string wide = base::UTF8ToUTF16(text);
    wide.push_back(u'\0');
    FPDFText_SetText(object, reinterpret_cast<FPDF_WIDESTRING>(wide.c_str()));
    FPDFPageObj_Transform(object, 1, 0, 0, 1, x, y);
    FPDFPage_InsertObject(page_.get(), object);
  }
  void Rect(float x, float y, float w, float h) {
    FPDF_PAGEOBJECT object = FPDFPageObj_CreateNewRect(x, y, w, h);
    FPDFPath_SetDrawMode(object, FPDF_FILLMODE_NONE, 1);
    FPDFPage_InsertObject(page_.get(), object);
  }
  // A grey picture covering most of the page, as a scanner makes.
  void Picture(double width = 612, double height = 792) {
    ScopedFPDFBitmap bitmap(FPDFBitmap_Create(60, 80, 0));
    FPDFBitmap_FillRect(bitmap.get(), 0, 0, 60, 80, 0xFF808080);
    FPDF_PAGEOBJECT object = FPDFPageObj_NewImageObj(document_.get());
    FPDF_PAGE pages[] = {page_.get()};
    FPDFImageObj_SetBitmap(pages, 1, object, bitmap.get());
    FPDFImageObj_SetMatrix(object, width - 40, 0, 0, height - 40, 20, 20);
    FPDFPage_InsertObject(page_.get(), object);
  }
  std::vector<uint8_t> Save() {
    Close();
    Collected out;
    out.version = 1;
    out.WriteBlock = &WriteBlockTo;
    FPDF_SaveAsCopy(document_.get(), &out, 0);
    return std::vector<uint8_t>(out.bytes.begin(), out.bytes.end());
  }

 private:
  void Close() {
    if (page_) FPDFPage_GenerateContent(page_.get());
    page_.reset();
  }
  ScopedFPDFDocument document_;
  ScopedFPDFPage page_;
};

// Lines of body text at 11 points, 14 apart, from `y` down.
double Paragraph(Maker& m, double y, const std::vector<std::string>& lines) {
  for (const std::string& line : lines) {
    m.Text(72, y, 11, line);
    y -= 14;
  }
  return y - 10;  // the space between paragraphs
}

// ---- reading the result ----

struct Read {
  base::DictValue json;
  crescent::SnapshotPdfRead raw;
  snapshot::Result written;
};

class FakeEncoder : public snapshot::Encoder {
 public:
  bool Encode(const snapshot::Image& image, int width, int quality, bool lossless, snapshot::Encoded* out) override {
    const int height = std::max(1, (image.height * width + image.width / 2) / image.width);
    out->bytes.assign(std::max<size_t>(static_cast<size_t>(width) * height / 40, 16), 'x');
    out->bytes.replace(0, 4, "RIFF");
    out->mime = "image/webp";
    out->width = width;
    out->height = height;
    return true;
  }
};

Read ReadAndWrite(const std::vector<uint8_t>& pdf, const std::string& title = "Tab title") {
  Read read;
  read.raw = crescent::ReadSnapshotPdf(pdf, "https://example.com/papers/study.pdf", title, kNow);
  if (auto dict = base::JSONReader::ReadDict(read.raw.json, base::JSON_PARSE_RFC)) read.json = std::move(*dict);
  std::vector<snapshot::Image> images;
  for (const auto& image : read.raw.images) {
    snapshot::Image out;
    out.id = image.id;
    out.kind = image.graphic ? snapshot::ImageKind::kGraphic : snapshot::ImageKind::kPhoto;
    out.width = image.bitmap.width();
    out.height = image.bitmap.height();
    out.rgba.resize(static_cast<size_t>(out.width) * out.height * 4);
    image.bitmap.readPixels(SkImageInfo::Make(out.width, out.height, kRGBA_8888_SkColorType, kUnpremul_SkAlphaType), out.rgba.data(),
                            static_cast<size_t>(out.width) * 4, 0, 0);
    images.push_back(std::move(out));
  }
  FakeEncoder encoder;
  if (!read.json.FindDict("refused")) read.written = snapshot::Write(read.raw.json, images, encoder);
  return read;
}

std::string RefusalOf(const Read& r) {
  const std::string* code = r.json.FindStringByDottedPath("refused.code");
  return code ? *code : std::string();
}

// The blocks as "tag:text" lines ("ul:a|b" for a list, "shot:p3", "figure:cover").
std::vector<std::string> Outline(const Read& r) {
  std::vector<std::string> out;
  const base::ListValue* blocks = r.json.FindList("blocks");
  if (!blocks) return out;
  auto text_of = [](const base::DictValue& d) {
    std::string text;
    if (const base::ListValue* c = d.FindList("c")) {
      for (const auto& v : *c) {
        if (v.is_string()) text += v.GetString();
      }
    }
    return text;
  };
  for (const auto& v : *blocks) {
    const base::DictValue* d = v.GetIfDict();
    if (!d) continue;
    const std::string tag = *d->FindString("t");
    if (tag == "shot") {
      out.push_back("shot:" + *d->FindString("src"));
    } else if (tag == "figure") {
      const base::DictValue* img = d->FindList("c")->front().GetIfDict();
      out.push_back("figure:" + (img ? *img->FindString("src") : std::string()));
    } else if (tag == "ul" || tag == "ol") {
      std::string items;
      for (const auto& li : *d->FindList("c")) items += (items.empty() ? "" : "|") + text_of(li.GetDict());
      out.push_back(tag + ":" + items);
    } else {
      out.push_back(tag + ":" + text_of(*d));
    }
  }
  return out;
}

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const auto& l : lines) out += l + "\n";
  return out;
}
bool Contains(const std::vector<std::string>& lines, const std::string& line) { return std::find(lines.begin(), lines.end(), line) != lines.end(); }

void ArticleWithAHeaderAListAndATable() {
  Maker m;
  // page 1: the title, a heading, two paragraphs (the first split over three lines, one word hyphenated at a break)
  m.Page();
  m.Text(72, 760, 9, "Snapshots - working draft");
  m.Text(72, 700, 24, "A Study of Saved Pages");
  m.Text(72, 660, 16, "Introduction");
  double y = Paragraph(m, 636, {"Saved pages should stay small and readable,", "so a copy keeps the text of the article and", "leaves the rest of the page out."});
  Paragraph(m, y, {"A second paragraph starts after a gap.", "It ends here."});
  m.Text(300, 40, 9, "1");
  // page 2: a heading, a bulleted list, a numbered list, a paragraph that goes on to page 3
  m.Page();
  m.Text(72, 760, 9, "Snapshots - working draft");
  m.Text(72, 700, 16, "Method");
  m.Text(72, 676, 11, "\xE2\x80\xA2 read the text of each page");
  m.Text(72, 662, 11, "\xE2\x80\xA2 keep pictures of the pages with tables");
  m.Text(72, 640, 11, "1. open the file in the sandbox");
  m.Text(72, 626, 11, "2. write the copy");
  Paragraph(m, 600, {"This paragraph does not end on this page, because the", "sentence carries on"});
  m.Text(300, 40, 9, "2");
  // page 3: the paragraph's end, a heading, and a ruled table (a picture of the page follows its text)
  m.Page();
  m.Text(72, 760, 9, "Snapshots - working draft");
  Paragraph(m, 720, {"over the page break."});
  m.Text(72, 690, 16, "Results");
  Paragraph(m, 666, {"The table below has the numbers. <script>alert(1)</script>"});
  for (int row = 0; row < 8; ++row) {
    for (int col = 0; col < 5; ++col) m.Rect(72 + col * 90, 400 + row * 20, 90, 20);
  }
  m.Text(300, 40, 9, "3");
  const Read r = ReadAndWrite(m.Save());
  const std::vector<std::string> outline = Outline(r);
  Check(RefusalOf(r).empty(), "an article is read: " + r.raw.json.substr(0, 200));
  Check(r.json.FindString("title") && *r.json.FindString("title") == "A Study of Saved Pages", "its title is the largest heading of page 1: " + r.raw.json.substr(0, 300));
  Check(!outline.empty() && outline.front() == "figure:cover", "a cover first:\n" + Joined(outline));
  Check(Contains(outline, "h2:Introduction") && Contains(outline, "h2:Method") && Contains(outline, "h2:Results"), "the headings:\n" + Joined(outline));
  Check(!Contains(outline, "h2:A Study of Saved Pages") && !Contains(outline, "h3:A Study of Saved Pages"), "the title is not written twice:\n" + Joined(outline));
  Check(Contains(outline, "p:Saved pages should stay small and readable, so a copy keeps the text of the article and leaves the rest of the page out."),
        "lines of a paragraph are joined:\n" + Joined(outline));
  Check(Contains(outline, "p:A second paragraph starts after a gap. It ends here."), "a gap starts a new paragraph:\n" + Joined(outline));
  Check(Contains(outline, "ul:read the text of each page|keep pictures of the pages with tables"), "a bulleted list:\n" + Joined(outline));
  Check(Contains(outline, "ol:open the file in the sandbox|write the copy"), "a numbered list:\n" + Joined(outline));
  Check(Contains(outline, "p:This paragraph does not end on this page, because the sentence carries on over the page break."),
        "a paragraph that goes over a page break is one:\n" + Joined(outline));
  const std::string all = Joined(outline);
  Check(all.find("working draft") == std::string::npos, "the running header is left out:\n" + all);
  Check(!Contains(outline, "p:1") && !Contains(outline, "p:2") && !Contains(outline, "p:3"), "and the page numbers:\n" + all);
  Check(Contains(outline, "shot:p3") && !Contains(outline, "shot:p2"), "a picture of the page with the table, only:\n" + all);
  Check(std::find(outline.begin(), outline.end(), "shot:p3") > std::find(outline.begin(), outline.end(), "h2:Results"), "after its text");
  Check(r.raw.json.find("\"capturedAt\":1800000000000") != std::string::npos, "capturedAt is an integer");
  Check(r.raw.json.find("#page=3") != std::string::npos, "the picture opens the page in the original");
  Check(r.written.ok, "the writer takes it: " + r.written.error);
  Check(r.written.html.find("<script") == std::string::npos && r.written.html.find("&lt;script&gt;") != std::string::npos, "text that looks like markup stays text");
  Check(r.written.images == 1 && r.written.shots == 1, "the cover and one page picture: " + base::NumberToString(r.written.images) + " " + base::NumberToString(r.written.shots));
}

// Paragraphs over page breaks (also past a page picture), two justified columns, and what counts as a page number.
void Breaks() {
  {
    Maker m;
    m.Page();
    m.Text(72, 760, 9, "mix");  // a word in the top margin, not a roman page number
    Paragraph(m, 700, {"The study looked at many saved pages, and the results are", "described in"});
    m.Page();
    double y = Paragraph(m, 700, {"Appendix B, which lists every page."});  // goes on with a capital: the last page stopped mid-sentence
    Paragraph(m, y, {"The numbers are shown in the table and"});
    for (int row = 0; row < 8; ++row) {
      for (int col = 0; col < 5; ++col) m.Rect(72 + col * 90, 300 + row * 20, 90, 20);
    }
    m.Text(300, 40, 9, "xiv");  // a roman page number
    m.Page();
    Paragraph(m, 700, {"they match the earlier study."});  // after the picture of page 2
    const Read r = ReadAndWrite(m.Save());
    const std::vector<std::string> outline = Outline(r);
    const std::string all = Joined(outline);
    Check(Contains(outline, "p:The study looked at many saved pages, and the results are described in Appendix B, which lists every page."),
          "a paragraph that stops mid-sentence goes on over the page, capital or not:\n" + all);
    Check(Contains(outline, "p:The numbers are shown in the table and they match the earlier study.") && Contains(outline, "shot:p2"),
          "and past the picture of a page:\n" + all);
    Check(Contains(outline, "p:mix") && all.find("xiv") == std::string::npos, "a word in the margin stays, a roman page number goes:\n" + all);
  }
  {
    // Two columns of justified text under a line that spans both: in each column, a short line that ends a sentence ends its paragraph.
    Maker m;
    m.Page();
    m.Text(72, 725, 11, "This line of body text runs across both of the columns, from the left margin to the right one.");
    const std::string full = "aaaa bbbb cccc dddd eeee ffff";  // every full line the same width
    for (const double x : {72.0, 330.0}) {
      double y = 700;
      for (const std::string& end : {std::string("One ends."), std::string("Two ends.")}) {
        for (int k = 0; k < 3; ++k, y -= 14) m.Text(x, y, 11, full);
        m.Text(x, y, 11, end);
        y -= 14;
      }
    }
    const Read r = ReadAndWrite(m.Save());
    const std::vector<std::string> outline = Outline(r);
    const std::string paragraph = "p:" + full + " " + full + " " + full + " ";
    Check(std::count(outline.begin(), outline.end(), paragraph + "One ends.") == 2 && std::count(outline.begin(), outline.end(), paragraph + "Two ends.") == 2,
          "two paragraphs in each column, a line across both notwithstanding:\n" + Joined(outline));
  }
}

void LongPdf() {
  Maker m;
  for (int i = 1; i <= 60; ++i) {
    m.Page();
    m.Text(72, 700, 11, "This is the text of page number " + base::NumberToString(i) + " of a long report, which goes on");
    m.Text(72, 686, 11, "for sixty pages, more than a snapshot keeps.");
  }
  const Read r = ReadAndWrite(m.Save());
  const base::ListValue* notes = r.json.FindList("notes");
  Check(notes && notes->size() == 1 && (*notes)[0].GetString() == "pages:50:60", "a long PDF keeps 50 pages and says so: " + r.raw.json.substr(0, 120));
  const std::string all = Joined(Outline(r));
  Check(all.find("page number 50 of") != std::string::npos && all.find("page number 51 of") == std::string::npos, "the first 50 pages");
  Check(r.written.ok && std::find(r.written.notes.begin(), r.written.notes.end(), "pages:50:60") != r.written.notes.end(), "and the writer notes it");
}

void Scans() {
  {
    Maker m;
    for (int i = 0; i < 3; ++i) {
      m.Page();
      m.Picture();
    }
    const Read r = ReadAndWrite(m.Save(), "scan.pdf");
    const std::vector<std::string> outline = Outline(r);
    const base::ListValue* notes = r.json.FindList("notes");
    Check(notes && notes->size() == 1 && (*notes)[0].GetString() == "images-only", "a scan is pictures only: " + r.raw.json.substr(0, 160));
    Check(outline == std::vector<std::string>({"figure:p1", "figure:p2", "figure:p3"}), "one picture a page:\n" + Joined(outline));
    Check(r.raw.images.size() == 3 && !r.raw.images[0].graphic && r.raw.images[0].bitmap.width() == crescent::kSnapshotPdfPageWidth, "drawn 1000 wide, as photos");
    Check(r.json.FindString("title") && *r.json.FindString("title") == "scan.pdf", "titled by the tab");
    Check(r.written.ok && r.written.images == 3, "the writer takes them");
  }
  {
    Maker m;
    for (int i = 0; i < 12; ++i) {
      m.Page();
      m.Picture();
    }
    Check(RefusalOf(ReadAndWrite(m.Save())) == "pdf-scanned", "a scan of more than 10 pages is refused");
  }
}

void Refusals() {
  {
    Maker m;
    for (int i = 0; i < crescent::kSnapshotPdfMaxPages + 1; ++i) m.Page(200, 200);
    Check(RefusalOf(ReadAndWrite(m.Save())) == "pdf-large", "more than 1000 pages is refused");
  }
  const std::vector<uint8_t> garbage = {'%', 'P', 'D', 'F', '-', '1', '.', '7', '\n', 'x', 'y', 'z'};
  Check(RefusalOf(ReadAndWrite(garbage)) == "error", "a damaged file is refused");
  Check(RefusalOf(ReadAndWrite({})) == "error", "no bytes are refused");
  // a tall page is drawn narrower, so a picture is at most 2400 pixels tall
  Maker m;
  m.Page(300, 3000);
  m.Picture(300, 3000);
  const Read r = ReadAndWrite(m.Save());
  Check(!r.raw.images.empty() && r.raw.images[0].bitmap.height() <= 2400, "a tall page is drawn at most 2400 tall");
  // an absurd page size (a MediaBox a billion points tall: PDF numbers have no exponents) is drawn, not overflowed
  Maker huge;
  huge.Page(10, 1e9);
  huge.Text(1, 100, 11, "A page far too tall.");
  const Read h = ReadAndWrite(huge.Save());
  // (its text isn't found at that size, so it is read as a one-page scan: its picture, "p1", 1000 wide at most and 2400 tall)
  Check(h.raw.images.size() == 1 && h.raw.images[0].bitmap.width() == 1 && h.raw.images[0].bitmap.height() == 2400,
        "a page a billion points tall is drawn 1 by 2400: " +
            (h.raw.images.empty() ? std::string("no picture")
                                  : base::NumberToString(h.raw.images[0].bitmap.width()) + "x" + base::NumberToString(h.raw.images[0].bitmap.height())));
}

}  // namespace

int main() {
  FPDF_InitLibrary();
  ArticleWithAHeaderAListAndATable();
  Breaks();
  LongPdf();
  Scans();
  Refusals();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
