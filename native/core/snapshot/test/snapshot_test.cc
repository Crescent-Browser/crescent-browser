// Copyright 2026 Crescent Authors. MIT License.
// Tests for the snapshot writer (native/core/snapshot): what it writes, what it refuses, what it leaves out, the size cap, and random trees, each file
// checked by a validator of the format (allowed elements, attributes, values and nesting). A fixed encoder stands in for WebP: webp_test.cc tests libwebp.
#include "native/core/snapshot/snapshot.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

using crescent::snapshot::Encoded;
using crescent::snapshot::Encoder;
using crescent::snapshot::Image;
using crescent::snapshot::ImageKind;
using crescent::snapshot::Inspect;
using crescent::snapshot::Limits;
using crescent::snapshot::Result;
using crescent::snapshot::Write;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const char* what, int line) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAILED line %d: %s\n", line, what);
  }
}
#define CHECK(x) Check((x), #x, __LINE__)

bool Has(const std::string& s, const std::string& needle) { return s.find(needle) != std::string::npos; }
size_t Count(const std::string& s, const std::string& needle) {
  size_t n = 0;
  for (size_t at = s.find(needle); at != std::string::npos; at = s.find(needle, at + needle.size())) ++n;
  return n;
}

// A fixed encoder: the size follows the pixels, the quality and, for a graphic, whether it is lossless ("noisy" graphics don't compress losslessly).
class FakeEncoder : public Encoder {
 public:
  bool Encode(const Image& image, int width, int quality, bool lossless, Encoded* out) override {
    ++calls;
    if (image.id.rfind("broken", 0) == 0) return false;
    const int height = std::max(1, (image.height * width + image.width / 2) / image.width);
    const size_t pixels = static_cast<size_t>(width) * height;
    size_t size;
    if (lossless) size = image.id.rfind("noisy", 0) == 0 ? pixels * 2 : pixels / 8;
    else size = pixels * static_cast<size_t>(quality) / scale;
    out->bytes.assign(std::max<size_t>(size, 16), 'x');
    out->bytes.replace(0, 4, "RIFF");
    out->mime = "image/webp";
    out->width = width;
    out->height = height;
    last_quality[image.id] = lossless ? -1 : quality;
    last_width[image.id] = width;
    return true;
  }
  int calls = 0;
  size_t scale = 400;  // bytes = pixels * quality / scale
  std::map<std::string, int> last_quality;
  std::map<std::string, int> last_width;
};

Image MakeImage(const std::string& id, int width, int height, ImageKind kind = ImageKind::kPhoto) {
  Image image;
  image.id = id;
  image.kind = kind;
  image.width = width;
  image.height = height;
  image.rgba.assign(static_cast<size_t>(width) * height * 4, 0x80);
  return image;
}

std::string Quote(const std::string& s) {  // a JSON string
  std::string out = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(static_cast<char>(c)); }
    else if (c < 0x20) { char buf[8]; std::snprintf(buf, sizeof buf, "\\u%04x", c); out += buf; }
    else out.push_back(static_cast<char>(c));
  }
  return out + "\"";
}

std::string Doc(const std::string& blocks, const std::string& extra = "") {
  return "{\"v\":1,\"url\":\"https://example.com/posts/rss?x=1#top\",\"title\":\"The quiet return of RSS\",\"capturedAt\":1764151200000" + extra +
         ",\"blocks\":[" + blocks + "]}";
}

// ---- The validator ----

struct Tag {
  std::string name;
  bool closing = false;
  std::vector<std::pair<std::string, std::string>> attributes;
};

const std::set<std::string> kVoid = {"meta", "br", "hr", "img"};
const std::set<std::string> kPhrasing = {"a", "em", "strong", "sub", "sup", "small", "mark", "del", "ins", "kbd", "cite", "q", "time", "abbr", "code",
                                         "br", "img", "span", "math"};
const std::set<std::string> kInlineOnly = {"p", "h1", "h2", "h3", "h4", "h5", "h6", "dt", "summary", "caption", "figcaption", "a", "em", "strong",
                                           "sub", "sup", "small", "mark", "del", "ins", "kbd", "cite", "q", "time", "abbr", "code", "span"};
const std::set<std::string> kFlow = {"p", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote", "section", "pre", "hr", "ul", "ol", "dl", "div", "figure",
                                     "details"};
const std::set<std::string> kMath = {"math", "annotation", "maction", "menclose", "merror", "mfrac", "mi", "mmultiscripts", "mn", "mo", "mover",
                                     "mpadded", "mphantom", "mprescripts", "mroot", "mrow", "ms", "mspace", "msqrt", "mstyle", "msub", "msubsup",
                                     "msup", "mtable", "mtd", "mtext", "mtr", "munder", "munderover", "none", "semantics"};
const std::set<std::string> kMathAttributes = {"accent", "accentunder", "columnspan", "depth", "displaystyle", "fence", "form", "height", "largeop",
                                               "linethickness", "lspace", "mathvariant", "maxsize", "minsize", "movablelimits", "notation",
                                               "rowspan", "rspace", "scriptlevel", "separator", "stretchy", "symmetric", "voffset", "width"};

bool Digits(const std::string& s) {
  if (s.empty() || s.size() > 7) return false;
  for (size_t i = 0; i < s.size(); ++i) if (!(std::isdigit(static_cast<unsigned char>(s[i])) || (i == 0 && s[i] == '-'))) return false;
  return true;
}

bool SafeValue(const std::string& v) {  // what an attribute value may hold: entities for & " ' < >, no raw ones
  for (size_t i = 0; i < v.size(); ++i) {
    if (v[i] == '<' || v[i] == '>' || v[i] == '"' || v[i] == '\'' || static_cast<unsigned char>(v[i]) < 0x20) return false;
    if (v[i] == '&') {
      const std::string rest = v.substr(i, 6);
      if (rest.rfind("&amp;", 0) != 0 && rest.rfind("&quot;", 0) != 0 && rest.rfind("&#39;", 0) != 0 && rest.rfind("&lt;", 0) != 0 &&
          rest.rfind("&gt;", 0) != 0)
        return false;
    }
  }
  return true;
}

bool ValidHref(const std::string& v) {
  if (v.rfind("#a", 0) == 0) return Digits(v.substr(2));
  return v.rfind("https://", 0) == 0 || v.rfind("http://", 0) == 0 || v.rfind("mailto:", 0) == 0;
}

bool ValidSrc(const std::string& v) {
  const std::string prefixes[] = {"data:image/webp;base64,", "data:image/jpeg;base64,", "data:image/png;base64,"};
  for (const std::string& p : prefixes) {
    if (v.rfind(p, 0) != 0) continue;
    for (size_t i = p.size(); i < v.size(); ++i) {
      const char c = v[i];
      if (!std::isalnum(static_cast<unsigned char>(c)) && c != '+' && c != '/' && c != '=') return false;
    }
    return v.size() > p.size();
  }
  return false;
}

// Checks a written file against the format: returns "" or what is wrong.
std::string Validate(const std::string& html) {
  if (html.rfind("<!doctype html>\n<html", 0) != 0) return "no doctype";
  std::vector<std::string> stack;
  size_t i = std::string("<!doctype html>\n").size();
  int styles = 0, csp = 0;
  std::string text_run;
  auto check_text = [&](const std::string& text) -> std::string {
    for (size_t k = 0; k < text.size(); ++k) {
      if (text[k] == '>') return "raw > in text";
      if (text[k] == '&') {
        const std::string rest = text.substr(k, 6);
        if (rest.rfind("&amp;", 0) != 0 && rest.rfind("&lt;", 0) != 0 && rest.rfind("&gt;", 0) != 0) return "raw & in text";
      }
      if (static_cast<unsigned char>(text[k]) < 0x20 && text[k] != '\n' && text[k] != '\t') return "control character in text";
    }
    if (!text.empty() && !stack.empty()) {
      const std::string& top = stack.back();
      const bool blank = text.find_first_not_of(" \n") == std::string::npos;
      if (!blank && (top == "ul" || top == "ol" || top == "dl" || top == "table" || top == "thead" || top == "tbody" || top == "tfoot" ||
                     top == "tr" || top == "html" || top == "head" || top == "pre" || top == "details" || top == "body" || top == "main"))
        return "text directly in <" + top + ">";
    }
    return "";
  };
  while (i < html.size()) {
    if (html[i] != '<') {
      const size_t next = html.find('<', i);
      const std::string text = html.substr(i, next == std::string::npos ? std::string::npos : next - i);
      if (const std::string e = check_text(text); !e.empty()) return e;
      i = next == std::string::npos ? html.size() : next;
      continue;
    }
    const size_t end = html.find('>', i);
    if (end == std::string::npos) return "unclosed tag";
    std::string raw = html.substr(i + 1, end - i - 1);
    i = end + 1;
    Tag tag;
    size_t k = 0;
    if (!raw.empty() && raw[0] == '/') {
      tag.closing = true;
      k = 1;
    }
    while (k < raw.size() && (std::isalnum(static_cast<unsigned char>(raw[k])) || raw[k] == '-')) tag.name.push_back(raw[k++]);
    if (tag.name.empty()) return "bad tag <" + raw + ">";
    while (k < raw.size()) {
      if (raw[k] != ' ') return "bad attribute syntax in <" + raw.substr(0, 80) + ">";
      ++k;
      std::string name;
      while (k < raw.size() && raw[k] != '=' && raw[k] != ' ') name.push_back(raw[k++]);
      std::string value;
      bool has_value = false;
      if (k < raw.size() && raw[k] == '=') {
        if (k + 1 >= raw.size() || raw[k + 1] != '"') return "unquoted attribute " + name;
        const size_t close = raw.find('"', k + 2);
        if (close == std::string::npos) return "unterminated attribute";
        value = raw.substr(k + 2, close - k - 2);
        has_value = true;
        k = close + 1;
      }
      if (!has_value && name != "open") return "attribute without value: " + name;
      const bool policy = tag.name == "meta" && name == "content" && value.rfind("default-src 'none';", 0) == 0;  // the fixed policy quotes its keywords
      if (!policy && !SafeValue(value)) return "unsafe value in " + name;
      tag.attributes.emplace_back(name, value);
    }
    const std::string& n = tag.name;
    const bool in_math = !stack.empty() && kMath.count(stack.back());
    if (tag.closing) {
      if (stack.empty() || stack.back() != n) return "misnested </" + n + ">";
      stack.pop_back();
      continue;
    }
    // Which elements exist, and where.
    static const std::set<std::string> kHtml = {"html", "head", "meta", "title", "style", "body", "div", "header", "main", "article", "footer",
                                                "section", "p", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote", "pre", "code", "hr", "br", "ul",
                                                "ol", "li", "dl", "dt", "dd", "a", "em", "strong", "sub", "sup", "small", "mark", "del", "ins",
                                                "kbd", "cite", "q", "time", "abbr", "table", "caption", "thead", "tbody", "tfoot", "tr", "th", "td",
                                                "figure", "figcaption", "img", "details", "summary", "span"};
    if (!kHtml.count(n) && !kMath.count(n)) return "element not allowed: " + n;
    if (in_math && !kMath.count(n)) return "HTML element inside math: " + n;
    if (n != "math" && kMath.count(n) && !in_math) return "MathML outside math: " + n;
    const std::string parent = stack.empty() ? "" : stack.back();
    if (!parent.empty() && kInlineOnly.count(parent) && !kPhrasing.count(n)) return "<" + n + "> inside <" + parent + ">";
    if (n == "a") for (const std::string& s : stack) if (s == "a") return "link in a link";
    if (n == "li" && parent != "ul" && parent != "ol") return "li outside a list";
    if ((parent == "ul" || parent == "ol") && n != "li") return n + " directly in a list";
    if ((n == "dt" || n == "dd") && parent != "dl") return n + " outside dl";
    if (parent == "dl" && n != "dt" && n != "dd") return n + " directly in dl";
    if (n == "tr" && parent != "thead" && parent != "tbody" && parent != "tfoot") return "tr outside a table section";
    if ((n == "td" || n == "th") && parent != "tr") return n + " outside tr";
    if (parent == "tr" && n != "td" && n != "th") return n + " directly in tr";
    if ((n == "thead" || n == "tbody" || n == "tfoot" || n == "caption") && parent != "table") return n + " outside table";
    if (parent == "table" && n != "thead" && n != "tbody" && n != "tfoot" && n != "caption") return n + " directly in table";
    if (n == "table" && parent != "div") return "table without its wrapper";
    if (n == "figcaption" && parent != "figure") return "figcaption outside figure";
    if (n == "summary" && parent != "details") return "summary outside details";
    if (parent == "pre" && n != "code") return n + " in pre";
    if (!stack.empty() && stack.back() == "code" && stack.size() >= 2 && stack[stack.size() - 2] == "pre") return n + " in a code block";
    if (n == "style") {
      if (++styles > 1 || parent != "head") return "a second style";
      const size_t close = html.find("</style>", i);
      if (close == std::string::npos || html.substr(i, close - i).find('<') != std::string::npos) return "style text";
      i = close + 8;
      continue;
    }
    if (n == "title") {
      const size_t close = html.find("</title>", i);
      if (close == std::string::npos) return "title";
      if (const std::string e = check_text(html.substr(i, close - i)); !e.empty() && e.rfind("text directly", 0) != 0) return "title: " + e;
      i = close + 8;
      continue;
    }
    // Attributes, by element.
    for (const auto& [name, value] : tag.attributes) {
      if (name.rfind("on", 0) == 0 || name == "style") return "forbidden attribute " + name;
      bool ok = false;
      if (name == "lang") ok = !value.empty() && value.size() <= 35 && value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") == std::string::npos;
      else if (name == "dir") ok = value == "ltr" || value == "rtl" || value == "auto";
      else if (name == "id") ok = n != "html" && value.size() > 1 && value[0] == 'a' && Digits(value.substr(1));
      else if (n == "meta") ok = name == "charset" || name == "http-equiv" || name == "content" || name == "name";
      else if (name == "class") {
        static const std::map<std::string, std::set<std::string>> kClasses = {
            {"div", {"cs", "cs-table"}}, {"header", {"cs-head"}}, {"footer", {"cs-foot"}},
            {"p", {"cs-site", "cs-meta", "cs-note", "cs-missing"}}, {"span", {"cs-missing"}}, {"figure", {"shot"}}};
        const auto it = kClasses.find(n);
        ok = it != kClasses.end() && it->second.count(value);
      } else if (name == "href") ok = n == "a" && ValidHref(value);
      else if (name == "target") ok = n == "a" && value == "_blank";
      else if (name == "rel") ok = n == "a" && value == "noopener noreferrer";
      else if (name == "src") ok = n == "img" && ValidSrc(value);
      else if (name == "alt") ok = n == "img";
      else if (name == "width" || name == "height") ok = (n == "img" && Digits(value)) || (kMath.count(n) && kMathAttributes.count(name));
      else if (name == "start") ok = n == "ol" && Digits(value);
      else if (name == "open") ok = n == "details";
      else if (name == "datetime") ok = n == "time" && value.size() <= 40;
      else if (name == "title") ok = n == "abbr";
      else if (name == "colspan" || name == "rowspan") ok = ((n == "td" || n == "th") && Digits(value)) || kMath.count(n);
      else if (name == "scope") ok = n == "th";
      else if (name == "data-lang") ok = n == "code";
      else if (name == "data-kind") ok = n == "figure";
      else if (name == "display") ok = n == "math" && value == "block";
      else if (name == "encoding") ok = n == "annotation" && value == "application/x-tex";
      else if (kMath.count(n) && kMathAttributes.count(name)) ok = true;
      if (!ok) return "attribute " + name + "=\"" + value.substr(0, 40) + "\" on <" + n + ">";
    }
    if (n == "meta") {
      for (const auto& [name, value] : tag.attributes) if (name == "http-equiv" && value == "Content-Security-Policy") ++csp;
    }
    if (!kVoid.count(n)) stack.push_back(n);
  }
  if (!stack.empty()) return "unclosed <" + stack.back() + ">";
  if (styles != 1 || csp != 1) return "style or policy missing";
  return "";
}

std::vector<size_t> UriLengths(const std::string& html) {
  std::vector<size_t> out;
  for (size_t at = html.find(";base64,"); at != std::string::npos; at = html.find(";base64,", at + 1)) out.push_back(html.find('"', at) - at - 8);
  return out;
}

std::string Body(const std::string& html) {
  const size_t a = html.find("<main><article>\n");
  const size_t b = html.find("</article></main>");
  return a == std::string::npos || b == std::string::npos ? std::string() : html.substr(a + 16, b - a - 16);
}

// ---- Tests ----

void WritesAnArticle() {
  FakeEncoder encoder;
  std::vector<Image> images = {MakeImage("i1", 1600, 900), MakeImage("s1", 800, 450, ImageKind::kGraphic)};
  const std::string json = Doc(
      "{\"t\":\"h1\",\"c\":[\"The quiet return of RSS\"]},"
      "{\"t\":\"p\",\"c\":[\"Feeds never went away. \",{\"t\":\"a\",\"href\":\"https://example.com/feeds\",\"c\":[\"A new wave\"]},\" of readers & \","
      "{\"t\":\"b\",\"c\":[\"bold\"]},\" \",{\"t\":\"i\",\"c\":[\"italic\"]},\" \",{\"t\":\"s\",\"c\":[\"old\"]},{\"t\":\"sup\",\"c\":[{\"t\":\"a\","
      "\"href\":\"https://example.com/posts/rss?x=1#fn1\",\"c\":[\"1\"]}]}]},"
      "{\"t\":\"figure\",\"c\":[{\"t\":\"img\",\"src\":\"i1\",\"alt\":\"A feed reader\"},{\"t\":\"figcaption\",\"c\":[\"The reader in 2026\"]}]},"
      "{\"t\":\"div\",\"c\":[{\"t\":\"ul\",\"c\":[{\"t\":\"li\",\"c\":[\"one\"]},\"  \",{\"t\":\"li\",\"c\":[\"two \",{\"t\":\"code\",\"c\":[\"x<y\"]}]}]}]},"
      "{\"t\":\"pre\",\"syntax\":\"js\",\"c\":[\"if (a < b) {\\n  go();\\n}\"]},"
      "{\"t\":\"shot\",\"src\":\"s1\",\"kind\":\"chart\",\"alt\":\"Readers by year\"},"
      "{\"t\":\"ol\",\"start\":3,\"c\":[{\"t\":\"li\",\"id\":\"fn1\",\"c\":[\"A footnote.\"]}]}",
      ",\"site\":\"Example\",\"byline\":\"Sam Lee\",\"published\":\"2026-11-20\",\"lang\":\"en\",\"notes\":[\"preview\",\"bogus\"]");
  const Result r = Write(json, images, encoder);
  CHECK(r.ok);
  CHECK(Validate(r.html).empty());
  if (!Validate(r.html).empty()) std::fprintf(stderr, "  %s\n", Validate(r.html).c_str());
  const std::string body = Body(r.html);
  // The exact body: a golden for the shapes (an image's base64 is shortened to its length).
  std::string shown = body;
  for (size_t at = shown.find(";base64,"); at != std::string::npos; at = shown.find(";base64,", at + 1)) {
    const size_t end = shown.find('"', at);
    shown.replace(at + 8, end - at - 8, "<" + std::to_string(end - at - 8) + ">");
  }
  const std::string golden =
      "<h1>The quiet return of RSS</h1>\n"
      "<p>Feeds never went away. <a href=\"https://example.com/feeds\" target=\"_blank\" rel=\"noopener noreferrer\">A new wave</a> of readers &amp; <strong>bold</strong> <em>italic</em> "
      "<del>old</del><sup><a href=\"#a1\">1</a></sup></p>\n"
      "<figure>\n<img src=\"data:image/webp;base64,<150136>\" alt=\"A feed reader\" width=\"1000\" height=\"563\"><figcaption>The reader in 2026</figcaption>\n"
      "</figure>\n"
      "<ul>\n<li>one</li>\n<li>two <code>x&lt;y</code></li>\n</ul>\n"
      "<pre><code data-lang=\"js\">if (a &lt; b) {\n  go();\n}</code></pre>\n"
      "<figure class=\"shot\" data-kind=\"chart\"><img src=\"data:image/webp;base64,<60000>\" alt=\"Readers by year\" width=\"800\" height=\"450\">"
      "<figcaption>Chart: Readers by year \xC2\xB7 <a href=\"https://example.com/posts/rss?x=1#top\" target=\"_blank\" rel=\"noopener noreferrer\">Open original</a></figcaption></figure>\n"
      "<ol start=\"3\">\n<li id=\"a1\">A footnote.</li>\n</ol>\n";
  CHECK(shown == golden);
  if (shown != golden) std::fprintf(stderr, "---- got:\n%s---- want:\n%s----\n", shown.c_str(), golden.c_str());
  // The header: site, no second h1 (the page's own heading is the title), byline and date, the known note only.
  CHECK(Has(r.html, "<p class=\"cs-site\"><a href=\"https://example.com/posts/rss?x=1#top\" target=\"_blank\" rel=\"noopener noreferrer\">Example</a></p>"));
  CHECK(Count(r.html, "<h1>") == 1);
  CHECK(Has(r.html, "<p class=\"cs-meta\">Sam Lee \xC2\xB7 <time datetime=\"2026-11-20\">2026-11-20</time></p>"));
  CHECK(Has(r.html, "Preview only"));
  CHECK(!Has(r.html, "bogus"));
  CHECK(Has(r.html, "<meta name=\"crescent-snapshot\" content=\"1.0\">"));
  CHECK(Has(r.html, "<meta name=\"crescent-captured\" content=\"2025-11-26T10:00:00Z\">"));
  CHECK(Has(r.html, "<html lang=\"en\">"));
  CHECK(Has(r.html, "Saved <time datetime=\"2025-11-26T10:00:00Z\">2025-11-26 10:00 UTC</time> from <a href=\"https://example.com/posts/rss?x=1#top\" target=\"_blank\" rel=\"noopener noreferrer\">example.com</a>"));
  // The photo is lossy at 80 and 1000 wide; the graphic lossless (its lossless size is far under three times the lossy one).
  CHECK(encoder.last_quality["i1"] == 80);
  CHECK(encoder.last_width["i1"] == 1000);
  CHECK(encoder.last_quality["s1"] == -1);
  CHECK(r.images == 1 && r.shots == 1 && r.left_out == 0);
  CHECK(r.notes.size() == 1 && r.notes[0] == "preview");
  // Inspect reads the head back.
  const auto info = Inspect(r.html);
  CHECK(info.ok && info.can_show && info.major == 1 && info.minor == 0);
  CHECK(info.source == "https://example.com/posts/rss?x=1#top");
  CHECK(info.captured == "2025-11-26T10:00:00Z");
  CHECK(info.site == "Example" && info.title == "The quiet return of RSS" && info.mode == "page");
}

void Refuses() {
  FakeEncoder encoder;
  CHECK(Write("not json", {}, encoder).error == "BAD_INPUT");
  CHECK(Write("[]", {}, encoder).error == "BAD_INPUT");
  CHECK(Write("{\"v\":2,\"url\":\"https://a.example/\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[]}", {}, encoder).error == "BAD_VERSION");
  CHECK(Write("{\"v\":0,\"url\":\"https://a.example/\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[\"x\"]}", {}, encoder).error == "BAD_INPUT");
  CHECK(Write("{\"v\":1,\"url\":\"ftp://a.example/\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[\"x\"]}", {}, encoder).error == "BAD_INPUT");
  CHECK(Write("{\"v\":1,\"url\":\"javascript:alert(1)\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[\"x\"]}", {}, encoder).error == "BAD_INPUT");
  CHECK(Write("{\"v\":1,\"url\":\"https://a.example/\",\"capturedAt\":1,\"blocks\":[\"x\"]}", {}, encoder).error == "BAD_INPUT");
  CHECK(Write("{\"v\":1,\"url\":\"https://a.example/\",\"title\":\"\",\"capturedAt\":-1,\"blocks\":[\"x\"]}", {}, encoder).error == "BAD_INPUT");
  CHECK(Write("{\"v\":1,\"url\":\"https://a.example/\",\"title\":\"\",\"capturedAt\":1.5,\"blocks\":[\"x\"]}", {}, encoder).error == "BAD_INPUT");
  CHECK(Write("{\"v\":1,\"url\":\"https://a.example/\",\"title\":\"\",\"capturedAt\":1,\"mode\":\"print\",\"blocks\":[\"x\"]}", {}, encoder).error ==
        "BAD_INPUT");
  CHECK(Write("{\"v\":1,\"url\":\"https://a.example/\",\"title\":\"t\",\"capturedAt\":1,\"blocks\":[]}", {}, encoder).error == "NO_CONTENT");
  CHECK(Write("{\"v\":1,\"url\":\"https://a.example/\",\"title\":\"t\",\"capturedAt\":1,\"blocks\":[\"  \",{\"t\":\"p\",\"c\":[\" \"]},{\"t\":\"img\"}]}",
              {}, encoder).error == "NO_CONTENT");
  // A page that is only a picture is content.
  const Result picture = Write(Doc("{\"t\":\"shot\",\"src\":\"s1\",\"kind\":\"map\"}"), {MakeImage("s1", 600, 400)}, encoder);
  CHECK(picture.ok && picture.shots == 1);
  CHECK(Validate(picture.html).empty());
  // Lone surrogates are not JSON the core accepts: the extractor sends well-formed strings.
  CHECK(Write(Doc("\"\\ud800\""), {}, encoder).error == "BAD_INPUT");
}

void EscapesWhatThePageSays() {
  FakeEncoder encoder;
  const std::string nasty = "</title><script>alert(1)</script>\"'&<b onclick=x>";
  const std::string json =
      "{\"v\":1,\"url\":\"https://a.example/p?q=\\\"><script>\",\"title\":" + Quote(nasty) + ",\"site\":" + Quote(nasty) + ",\"byline\":" + Quote(nasty) +
      ",\"published\":" + Quote("2026\"><x>") + ",\"lang\":" + Quote("en\" onload=\"x") + ",\"dir\":\"sideways\",\"capturedAt\":0,\"blocks\":[" +
      "{\"t\":\"p\",\"style\":\"color:red\",\"onclick\":\"x()\",\"class\":\"evil\",\"c\":[" + Quote(nasty + std::string("\x01\x7f\r\nend")) + "]}," +
      "{\"t\":\"script\",\"c\":[\"alert(2)\"]},{\"t\":\"style\",\"c\":[\"body{display:none}\"]},{\"t\":\"iframe\",\"src\":\"https://evil.example/\"}," +
      "{\"t\":\"p\",\"c\":[{\"t\":\"a\",\"href\":\"javascript:alert(1)\",\"c\":[\"js\"]},{\"t\":\"a\",\"href\":\" JaVaScRiPt:alert(1)\",\"c\":[\"js2\"]}," +
      "{\"t\":\"a\",\"href\":\"data:text/html,<script>\",\"c\":[\"data\"]},{\"t\":\"a\",\"href\":\"vbscript:x\",\"c\":[\"vb\"]}," +
      "{\"t\":\"a\",\"href\":\"https://ok.example/a\\\" onmouseover=\\\"x\",\"c\":[\"space\"]},{\"t\":\"a\",\"href\":\"//evil.example/\",\"c\":[\"rel\"]}," +
      "{\"t\":\"a\",\"href\":\"https:evil\",\"c\":[\"noslash\"]},{\"t\":\"a\",\"href\":\"HTTPS://OK.example/\\\"q\",\"c\":[\"quote\"]}," +
      "{\"t\":\"a\",\"href\":\"mailto:a@b.example\",\"c\":[\"mail\"]},{\"t\":\"a\",\"href\":\"https://ok.example/caf\\u00e9\",\"c\":[\"utf8\"]}," +
      "{\"t\":\"a\",\"href\":\"#nowhere\",\"c\":[\"lost\"]}]}," +
      "{\"t\":\"p\",\"c\":[{\"t\":\"img\",\"src\":\"missing\",\"alt\":\"a \\\"quoted\\\" <alt>\"},{\"t\":\"img\",\"src\":\"i1\",\"alt\":\"x\\\" onerror=\\\"y\"}," +
      "{\"t\":\"time\",\"datetime\":\"2026-01-01\\\"x\",\"c\":[\"t\"]},{\"t\":\"abbr\",\"title\":\"<\\\"&>\",\"c\":[\"ab\"]}," +
      "{\"t\":\"code\",\"c\":[\"x\"]},{\"t\":\"pre\",\"c\":[\"block in inline\"]}]}," +
      "{\"t\":\"pre\",\"syntax\":\"js\\\" x\",\"c\":[\"a\",{\"t\":\"b\",\"c\":[\"<b>\"]},{\"t\":\"br\"},{\"t\":\"img\",\"src\":\"i1\"}]}," +
      "{\"t\":\"math\",\"display\":\"block\",\"c\":[{\"t\":\"mi\",\"mathvariant\":\"bold\\\" x=\\\"\",\"href\":\"javascript:1\",\"c\":[\"x\"]}," +
      "{\"t\":\"p\",\"c\":[\"<p>\"]},{\"t\":\"annotation-xml\",\"encoding\":\"text/html\",\"c\":[\"<img>\"]}," +
      "{\"t\":\"semantics\",\"c\":[{\"t\":\"mn\",\"mathvariant\":\"normal\",\"c\":[\"2\"]},{\"t\":\"annotation\",\"encoding\":\"text/html\",\"c\":[\"h\"]}," +
      "{\"t\":\"annotation\",\"encoding\":\"application/x-tex\",\"c\":[\"\\\\frac{1}{2}\"]}]}]}," +
      "{\"t\":\"a\",\"href\":\"https://a.example/\",\"c\":[{\"t\":\"a\",\"href\":\"https://b.example/\",\"c\":[\"nested\"]},{\"t\":\"p\",\"c\":[\"para\"]}]}," +
      "{\"t\":\"table\",\"c\":[\"loose text\",{\"t\":\"tr\",\"c\":[\"cell text\",{\"t\":\"td\",\"colspan\":999,\"rowspan\":-3,\"c\":[\"c\"]},{\"t\":\"th\",\"scope\":\"x\\\"\",\"c\":[\"h\"]}]}]}," +
      "{\"t\":\"ul\",\"c\":[\"stray\",{\"t\":\"p\",\"c\":[\"para in list\"]},{\"t\":\"li\",\"c\":[{\"t\":\"li\",\"c\":[\"li in li\"]}]}]}," +
      "{\"t\":\"dl\",\"c\":[{\"t\":\"dt\",\"c\":[{\"t\":\"p\",\"c\":[\"term\"]}]},\"stray\",{\"t\":\"dd\",\"c\":[\"def\"]}]}," +
      "{\"t\":\"details\",\"open\":true,\"c\":[{\"t\":\"p\",\"c\":[\"body\"]}]},{\"t\":\"li\",\"c\":[\"orphan\"]},{\"t\":\"td\",\"c\":[\"orphan cell\"]}," +
      "{\"t\":\"figcaption\",\"c\":[\"orphan caption\"]},{\"t\":\"shot\",\"src\":\"s9\",\"kind\":\"<x>\",\"href\":\"javascript:1\"}" + "]}";
  const Result r = Write(json, {MakeImage("i1", 100, 100)}, encoder);
  CHECK(r.ok);
  const std::string problem = Validate(r.html);
  CHECK(problem.empty());
  if (!problem.empty()) std::fprintf(stderr, "  %s\n", problem.c_str());
  CHECK(!Has(r.html, "<script"));
  CHECK(!Has(r.html, "onclick=x>") && !Has(r.html, "onclick=\""));
  CHECK(!Has(r.html, "onerror=\""));
  CHECK(!Has(r.html, "onload"));
  CHECK(!Has(r.html, "onmouseover=\""));
  CHECK(!Has(r.html, "javascript:"));
  CHECK(!Has(r.html, "JaVaScRiPt"));
  CHECK(!Has(r.html, "vbscript"));
  CHECK(!Has(r.html, "data:text"));
  CHECK(!Has(r.html, "evil.example"));
  CHECK(!Has(r.html, "iframe"));
  CHECK(!Has(r.html, "display:none"));
  CHECK(!Has(r.html, "color:red"));
  CHECK(!Has(r.html, "class=\"evil\""));
  CHECK(!Has(r.html, "sideways"));
  CHECK(!Has(r.html, "alert(2)"));  // a script's or a style's content is left out with it
  CHECK(Has(r.html, "&lt;/title&gt;"));
  CHECK(Has(r.html, "&lt;/title&gt;&lt;script&gt;alert(1)&lt;/script&gt;\"'&amp;&lt;b onclick=x&gt;"));
  CHECK(Has(r.html, "<title>&lt;/title&gt;&lt;script&gt;"));
  CHECK(Has(r.html, "content=\"https://a.example/p?q=%22%3E%3Cscript%3E\""));
  CHECK(Has(r.html, "href=\"https://ok.example/%22q\""));
  CHECK(Has(r.html, "href=\"mailto:a@b.example\""));
  CHECK(Has(r.html, "href=\"https://ok.example/caf%C3%A9\""));
  CHECK(Has(r.html, ">lost<") && !Has(r.html, "#nowhere"));
  CHECK(Has(r.html, "<span class=\"cs-missing\">Picture: a \"quoted\" &lt;alt&gt;</span>"));
  CHECK(Has(r.html, "alt=\"x&quot; onerror=&quot;y\""));
  CHECK(Has(r.html, "<time>t</time>"));
  CHECK(Has(r.html, "<abbr title=\"&lt;&quot;&amp;&gt;\">ab</abbr>"));
  CHECK(Has(r.html, "<pre><code>a&lt;b&gt;\n</code></pre>"));
  CHECK(Has(r.html, "<mi>x</mi>&lt;p&gt;"));
  CHECK(!Has(r.html, "annotation-xml") && !Has(r.html, "text/html"));
  CHECK(Has(r.html, "<annotation encoding=\"application/x-tex\">\\frac{1}{2}</annotation>"));
  CHECK(Has(r.html, "<mn mathvariant=\"normal\">2</mn>"));
  CHECK(Has(r.html, "<a href=\"https://a.example/\" target=\"_blank\" rel=\"noopener noreferrer\">nested para </a>") || Has(r.html, "<a href=\"https://a.example/\" target=\"_blank\" rel=\"noopener noreferrer\">nested  para </a>"));
  CHECK(Has(r.html, "colspan=\"20\"") && !Has(r.html, "rowspan"));
  CHECK(!Has(r.html, "loose text") && !Has(r.html, "cell text"));
  CHECK(Has(r.html, "<li>stray</li>") && Has(r.html, "<li><p>para in list</p>\n</li>"));
  CHECK(Has(r.html, "<details open>\n<summary>Details</summary>"));
  CHECK(Has(r.html, "<p>orphan</p>") && Has(r.html, "<p>orphan cell</p>") && Has(r.html, "<p>orphan caption</p>"));
  CHECK(Has(r.html, "<p class=\"cs-missing\">Interactive part (not kept) \xC2\xB7 <a href=\"https://a.example/p?q=%22%3E%3Cscript%3E\" target=\"_blank\" rel=\"noopener noreferrer\">Open original</a></p>"));
  CHECK(Has(r.html, "end") && !Has(r.html, "\x01") && !Has(r.html, "\x7f") && !Has(r.html, "\r"));
  CHECK(r.left_out == 2);  // "missing" and "s9" were never passed
}

void KeepsTheLimits() {
  FakeEncoder encoder;
  // 70 pictures: the first 60 are kept.
  std::string blocks;
  std::vector<Image> images;
  for (int k = 1; k <= 70; ++k) {
    blocks += std::string(k > 1 ? "," : "") + "{\"t\":\"p\",\"c\":[{\"t\":\"img\",\"src\":\"i" + std::to_string(k) + "\",\"alt\":\"p" + std::to_string(k) + "\"}]}";
    images.push_back(MakeImage("i" + std::to_string(k), 200, 100));
  }
  Result r = Write(Doc(blocks), images, encoder);
  CHECK(r.ok && r.images == 60 && r.left_out == 10);
  CHECK(Has(r.html, "alt=\"p60\"") && !Has(r.html, "alt=\"p61\"") && Has(r.html, "Picture: p61"));
  CHECK(Has(r.html, "Some pictures were left out"));
  CHECK(Validate(r.html).empty());

  // 10 screenshots: 8 are kept; one too tall at 1000 wide, and the pixel budget.
  blocks.clear();
  images.clear();
  for (int k = 1; k <= 10; ++k) {
    blocks += std::string(k > 1 ? "," : "") + "{\"t\":\"shot\",\"src\":\"s" + std::to_string(k) + "\",\"kind\":\"video\"}";
    images.push_back(MakeImage("s" + std::to_string(k), 500, 300));
  }
  images[1] = MakeImage("s2", 1000, 2401);
  r = Write(Doc(blocks), images, encoder);
  CHECK(r.ok && r.shots == 8 && r.left_out == 2);
  CHECK(Count(r.html, "(not kept)") == 2);
  Limits few;
  few.max_shot_pixels = 500 * 300 * 3;
  r = Write(Doc(blocks), images, encoder, few);
  CHECK(r.ok && r.shots == 3);

  // Wider images are scaled to 1000; a broken encoder leaves the picture out.
  r = Write(Doc("{\"t\":\"img\",\"src\":\"i1\"},{\"t\":\"img\",\"src\":\"broken1\",\"alt\":\"b\"}"),
            {MakeImage("i1", 3000, 1500), MakeImage("broken1", 10, 10)}, encoder);
  CHECK(r.ok && r.images == 1 && r.left_out == 1);
  CHECK(Has(r.html, "width=\"1000\" height=\"500\""));
  // Malformed pixels are left out.
  Image bad = MakeImage("i1", 10, 10);
  bad.rgba.pop_back();
  r = Write(Doc("\"x\",{\"t\":\"img\",\"src\":\"i1\",\"alt\":\"a\"}"), {bad}, encoder);
  CHECK(r.ok && r.images == 0 && r.left_out == 1);

  // A noisy graphic, whose lossless size is over three times the lossy one, is lossy.
  r = Write(Doc("{\"t\":\"shot\",\"src\":\"noisy1\",\"kind\":\"canvas\"},{\"t\":\"shot\",\"src\":\"s2\",\"kind\":\"canvas\"}"),
            {MakeImage("noisy1", 400, 300, ImageKind::kGraphic), MakeImage("s2", 400, 300, ImageKind::kGraphic)}, encoder);
  // the fake's sizes: noisy1 lossy at 80 is 24,000 bytes (32,000 in base64), s2 lossless 15,000 (20,000)
  CHECK(r.ok && UriLengths(r.html) == std::vector<size_t>({32000, 20000}));

  // One picture over its own 500 KB cap at quality 80 fits at a lower quality.
  FakeEncoder heavy;
  heavy.scale = 100;
  r = Write(Doc("{\"t\":\"img\",\"src\":\"i1\"}"), {MakeImage("i1", 1000, 700)}, heavy);  // 700,000 * 80 / 100 = 560,000 > 512,000
  CHECK(r.ok && r.images == 1 && heavy.last_quality["i1"] == 72);  // the rungs from 80 to 55 are 72, 64 and 55

  // Tables: 200 rows by 20 columns.
  std::string row = "{\"t\":\"tr\",\"c\":[";
  for (int c = 0; c < 25; ++c) row += std::string(c ? "," : "") + "{\"t\":\"td\",\"c\":[\"" + std::to_string(c) + "\"]}";
  row += "]}";
  std::string rows;
  for (int k = 0; k < 250; ++k) rows += std::string(k ? "," : "") + row;
  r = Write(Doc("{\"t\":\"table\",\"c\":[{\"t\":\"caption\",\"c\":[\"Big\"]},{\"t\":\"thead\",\"c\":[" + row + "]}," + rows + "]}"), {}, encoder);
  CHECK(r.ok);
  CHECK(Count(r.html, "<tr>") == 200);
  CHECK(Count(r.html, "<td>") == 200 * 20);
  CHECK(Has(r.html, "<caption>Big</caption>") && Has(r.html, "<thead>") && Has(r.html, "<tbody>"));
  CHECK(std::find(r.notes.begin(), r.notes.end(), "shortened") != r.notes.end());
  CHECK(Validate(r.html).empty());

  // Text: 250,000 characters, cut with an ellipsis.
  std::string words;
  while (words.size() < 300000) words += "word\xC3\xA9 ";  // two-byte characters count once
  r = Write(Doc(Quote(words)), {}, encoder);
  CHECK(r.ok && r.text <= 250000 && r.text > 249950);  // cut at a space, the ellipsis counted
  CHECK(Has(r.html, "Shortened to keep this copy small."));
  CHECK(Has(r.html, "\xE2\x80\xA6</p>"));
  CHECK(Validate(r.html).empty());
  // Text after the cut is left out, and so are its pictures.
  r = Write(Doc(Quote(words) + ",{\"t\":\"p\",\"c\":[\"after\"]},{\"t\":\"img\",\"src\":\"i1\"}"), {MakeImage("i1", 10, 10)}, encoder);
  CHECK(r.ok && !Has(Body(r.html), "after") && r.images == 0);
}

// A picture the caller had no room for is passed without pixels: its words stand in, and the copy says pictures were left out.
void LeftOutByTheCaller() {
  FakeEncoder encoder;
  Image picture, shot;
  picture.id = "i1";
  picture.left_out = true;
  shot.id = "s1";
  shot.left_out = true;
  const std::string blocks = "\"x\",{\"t\":\"img\",\"src\":\"i1\",\"alt\":\"a\"},{\"t\":\"shot\",\"src\":\"s1\",\"kind\":\"map\"}";
  Result r = Write(Doc(blocks), {picture, shot}, encoder);
  CHECK(r.ok && r.images == 0 && r.shots == 0 && r.left_out == 2 && encoder.calls == 0);
  CHECK(Has(r.html, "Picture: a") && Has(r.html, "(not kept)") && Has(r.html, "Some pictures were left out"));
  CHECK(std::count(r.notes.begin(), r.notes.end(), "images-left-out") == 1);
  CHECK(Validate(r.html).empty());
  // The mark wins over any pixels that came with it.
  Image marked = MakeImage("i1", 10, 10);
  marked.left_out = true;
  r = Write(Doc("\"x\",{\"t\":\"img\",\"src\":\"i1\"}"), {marked}, encoder);
  CHECK(r.ok && r.images == 0 && r.left_out == 1 && encoder.calls == 0 && Has(r.html, "Some pictures were left out"));
}

void FitsTheCap() {
  // 30 photos of 1000x700 at 80: 30 * 140 KB = 4.2 MB, base64 5.6 MB: under the cap. With the fake's scale 40: 1.4 MB each, over the image cap...
  // So use the file cap: 3 MB, photos of 1000x700 at 80/400 = 140 KB (187 KB in base64): 30 of them = 5.6 MB.
  FakeEncoder encoder;
  std::string blocks;
  std::vector<Image> images;
  for (int k = 1; k <= 30; ++k) {
    blocks += std::string(k > 1 ? "," : "") + "{\"t\":\"p\",\"c\":[\"para " + std::to_string(k) + "\",{\"t\":\"img\",\"src\":\"i" + std::to_string(k) + "\"}]}";
    images.push_back(MakeImage("i" + std::to_string(k), 1000, 700));
  }
  Limits limits;
  limits.max_bytes = 4'000'000;  // quality alone fits it: 30 * 700,000 * q / 400 * 4/3 <= 4 MB at q <= 57
  Result r = Write(Doc(blocks), images, encoder, limits);
  CHECK(r.ok && r.html.size() <= limits.max_bytes && r.images == 30);
  CHECK(std::find(r.notes.begin(), r.notes.end(), "images-reduced") != r.notes.end());
  CHECK(!Has(r.html, "Some pictures were left out"));
  CHECK(encoder.last_quality["i1"] == 55);
  CHECK(Validate(r.html).empty());

  limits.max_bytes = 3'000'000;  // then narrower: at 800 wide and 55, 30 * 448,000 * 55 / 400 * 4/3 = 2.46 MB
  encoder = FakeEncoder();
  r = Write(Doc(blocks), images, encoder, limits);
  CHECK(r.ok && r.html.size() <= limits.max_bytes && r.images == 30);
  CHECK(encoder.last_width["i30"] <= 900);

  limits.max_bytes = 1'000'000;  // then pictures from the bottom of the page go
  encoder = FakeEncoder();
  r = Write(Doc(blocks), images, encoder, limits);
  CHECK(r.ok && r.html.size() <= limits.max_bytes);
  CHECK(r.images > 0 && r.images < 30 && r.left_out == 30 - r.images);
  CHECK(Has(r.html, "Some pictures were left out"));
  // the kept ones are the first on the page
  CHECK(Has(Body(r.html), "para 1<img"));
  CHECK(!Has(Body(r.html), "para 30<img"));
  CHECK(Validate(r.html).empty());

  limits.max_bytes = 70'000;  // and last the text
  std::string words;
  while (words.size() < 200000) words += "words ";
  encoder = FakeEncoder();
  r = Write(Doc(Quote(words) + "," + blocks), images, encoder, limits);
  CHECK(r.ok && r.html.size() <= limits.max_bytes && r.images == 0);
  CHECK(r.text < 70000);
  CHECK(std::find(r.notes.begin(), r.notes.end(), "shortened") != r.notes.end());
  CHECK(Validate(r.html).empty());

  limits.max_bytes = 2000;  // smaller than the stylesheet: refused
  CHECK(Write(Doc("\"x\""), {}, encoder, limits).error == "TOO_LARGE");
}

void Anchors() {
  FakeEncoder encoder;
  const std::string json = Doc(
      "{\"t\":\"p\",\"c\":[{\"t\":\"a\",\"href\":\"#intro\",\"c\":[\"to intro\"]},\" \",{\"t\":\"a\",\"href\":\"https://example.com/posts/rss?x=1#notes\","
      "\"c\":[\"to notes\"]},\" \",{\"t\":\"a\",\"href\":\"https://example.com/other#notes\",\"c\":[\"elsewhere\"]}]},"
      "{\"t\":\"h2\",\"id\":\"intro\",\"c\":[\"Intro\"]},{\"t\":\"section\",\"id\":\"notes\",\"c\":[\"Notes\"]},{\"t\":\"h2\",\"id\":\"intro\",\"c\":[\"Again\"]},"
      "{\"t\":\"h3\",\"id\":\"unlinked\",\"c\":[\"Plain\"]}");
  const Result r = Write(json, {}, encoder);
  CHECK(r.ok && Validate(r.html).empty());
  CHECK(Has(r.html, "<a href=\"#a1\">to intro</a>"));
  CHECK(Has(r.html, "<a href=\"#a2\">to notes</a>"));
  CHECK(Has(r.html, "<a href=\"https://example.com/other#notes\" target=\"_blank\" rel=\"noopener noreferrer\">elsewhere</a>"));
  CHECK(Has(r.html, "<h2 id=\"a1\">Intro</h2>"));
  CHECK(Has(r.html, "<section id=\"a2\">"));
  CHECK(Has(r.html, "<h2>Again</h2>"));  // an id is written once
  CHECK(Has(r.html, "<h3>Plain</h3>"));
  // The header's title is written when the page doesn't start with it.
  CHECK(Has(r.html, "<h1>The quiet return of RSS</h1>"));
}

void Deep() {
  FakeEncoder encoder;
  std::string open, close;
  for (int k = 0; k < 120; ++k) {
    open += "{\"t\":\"" + std::string(k % 2 ? "section" : "blockquote") + "\",\"c\":[";
    close += "]}";
  }
  const Result r = Write(Doc(open + "\"deep text\"," + "{\"t\":\"em\",\"c\":[\"deeper\"]}" + close), {}, encoder);
  CHECK(r.ok && Validate(r.html).empty());
  CHECK(Has(r.html, "deep text") && Has(r.html, "deeper"));
  CHECK(Count(r.html, "<blockquote>") <= 51);
  // Beyond what the parser takes: refused as a whole (the extractor keeps to 128 levels).
  open.clear();
  close.clear();
  for (int k = 0; k < 200; ++k) {
    open += "{\"t\":\"b\",\"c\":[";
    close += "]}";
  }
  CHECK(Write(Doc(open + "\"x\"" + close), {}, encoder).error == "BAD_INPUT");
}

// The review's findings, each with the input that showed it.
void ReviewFindings() {
  FakeEncoder encoder;
  // A backslash is a slash to a browser: the host the copy shows is the host its links open.
  Result r = Write("{\"v\":1,\"url\":\"https://evil.example\\\\@accounts.google.com/secret\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[\"x\","
                   "{\"t\":\"a\",\"href\":\"https://evil.example\\\\@good.example/\",\"c\":[\"y\"]}]}",
                   {}, encoder);
  CHECK(r.ok && Validate(r.html).empty());
  CHECK(Has(r.html, "<title>evil.example</title>"));
  CHECK(Has(r.html, "href=\"https://evil.example/@accounts.google.com/secret\""));
  CHECK(Has(r.html, "href=\"https://evil.example/@good.example/\""));
  CHECK(!Has(r.html, "\\") && !Has(r.html, ">accounts.google.com<"));
  // mailto with an encoded line break is dropped (its text stays)
  r = Write(Doc("{\"t\":\"a\",\"href\":\"mailto:a@b.example%0ABcc:c@d.example\",\"c\":[\"mail\"]},{\"t\":\"a\",\"href\":\"mailto:a@b.example%0d\",\"c\":[\"m2\"]}"),
            {}, encoder);
  CHECK(r.ok && !Has(r.html, "mailto:") && Has(r.html, "mail") && Has(r.html, "m2"));

  // Placeholders are text: they count against the limit, are cut with it, and are content on their own.
  std::string missing;
  for (int k = 0; k < 20; ++k) missing += "{\"t\":\"img\",\"src\":\"gone" + std::to_string(k) + "\",\"alt\":\"ALTTEXT-ALTTEXT-ALTTEXT-ALTTEXT\"},";
  Limits five;
  five.max_text = 5;
  r = Write(Doc(missing + "\"hello world more text here\""), {}, encoder, five);
  CHECK(r.ok && r.text <= 5 && Count(r.html, "ALTTEXT") <= 1);
  r = Write(Doc("{\"t\":\"img\",\"src\":\"missing\",\"alt\":\"A long description of the picture\"}"), {}, encoder);
  CHECK(r.ok && Has(r.html, "Picture: A long description of the picture"));
  r = Write(Doc("{\"t\":\"shot\",\"src\":\"gone\",\"kind\":\"video\",\"alt\":\"Interview\"}"), {}, encoder);
  CHECK(r.ok && Has(r.html, "Video: Interview (not kept)"));
  std::string shots;
  for (int k = 0; k < 40; ++k) shots += "{\"t\":\"shot\",\"src\":\"gone" + std::to_string(k) + "\",\"kind\":\"video\",\"alt\":\"Interview segment\"},";
  Limits small;
  small.max_bytes = 6000;
  r = Write(Doc(shots + "\"hello\""), {}, encoder, small);
  CHECK(r.ok && r.html.size() <= 6000);  // the placeholders are cut like text, not refused
  CHECK(Validate(r.html).empty());
  // breaks count too
  std::string breaks;
  for (int k = 0; k < 50; ++k) breaks += "{\"t\":\"br\"},";
  r = Write(Doc("{\"t\":\"p\",\"c\":[\"a\"," + breaks + "\"b\"]}"), {}, encoder, five);
  CHECK(r.ok && Count(r.html, "<br>") <= 4 && r.text <= 5);

  // One id as a screenshot and as a picture: both are kept, from the one image.
  r = Write(Doc("{\"t\":\"shot\",\"src\":\"x1\",\"kind\":\"canvas\"},{\"t\":\"p\",\"c\":[\"t\",{\"t\":\"img\",\"src\":\"x1\",\"alt\":\"pic\"}]}"),
            {MakeImage("x1", 100, 60)}, encoder);
  CHECK(r.ok && r.shots == 1 && r.images == 1 && !Has(r.html, "Picture: pic"));
  // The same picture twice is written twice and counted twice: the cap still holds, and the estimate is right.
  std::string twice;
  for (int k = 0; k < 6; ++k) twice += "{\"t\":\"p\",\"c\":[\"para\",{\"t\":\"img\",\"src\":\"i1\"}]},";
  Limits cap;
  cap.max_bytes = 900'000;
  r = Write(Doc(twice + "\"end\""), {MakeImage("i1", 1000, 700)}, encoder, cap);  // 140 KB, 187 KB in base64, six times: 1.1 MB
  CHECK(r.ok && r.html.size() <= 900'000 && Count(r.html, "<img") == 6);

  // Very tall and very wide pictures are scaled, not dropped.
  r = Write(Doc("\"t\",{\"t\":\"img\",\"src\":\"tall\"},{\"t\":\"img\",\"src\":\"wide\"}"), {MakeImage("tall", 800, 20000), MakeImage("wide", 20000, 10)},
            encoder);
  CHECK(r.ok && r.images == 2 && r.left_out == 0);
  CHECK(encoder.last_width["tall"] <= 400 && encoder.last_width["wide"] == 1000);  // narrowed until it fits its 500 KB

  // A row's columns count its colspans.
  std::string cells;
  for (int k = 0; k < 20; ++k) cells += std::string(k ? "," : "") + "{\"t\":\"td\",\"colspan\":20,\"c\":[\"c\"]}";
  r = Write(Doc("{\"t\":\"table\",\"c\":[{\"t\":\"tr\",\"c\":[" + cells + "]}]}"), {}, encoder);
  CHECK(r.ok && Count(r.html, "<td") == 1 && Has(r.html, "colspan=\"20\""));
  r = Write(Doc("{\"t\":\"table\",\"c\":[{\"t\":\"tr\",\"c\":[{\"t\":\"td\",\"c\":[\"a\"]},{\"t\":\"td\",\"colspan\":30,\"c\":[\"b\"]}]}]}"), {}, encoder);
  CHECK(r.ok && Has(r.html, "colspan=\"19\""));

  // A version part longer than four digits is not a version.
  CHECK(!Inspect("<head><meta name=\"crescent-snapshot\" content=\"4294967297.0\"></head>").ok);
  CHECK(!Inspect("<head><meta name=\"crescent-snapshot\" content=\"2147483648.0\"></head>").ok);
  CHECK(!Inspect("<head><meta name=\"crescent-snapshot\" content=\"1.12345\"></head>").ok);
  CHECK(Inspect("<head><meta name=\"crescent-snapshot\" content=\"9999.9999\"></head>").major == 9999);
}

// What the desktop's live test showed on real pages.
void LiveFindings() {
  FakeEncoder encoder;
  // a link or an emphasis around only spaces (an icon the extractor left out) is not written, nor is a list item of nothing
  Result r = Write(Doc("{\"t\":\"ul\",\"c\":[{\"t\":\"li\",\"c\":[{\"t\":\"a\",\"href\":\"https://ok.example/\",\"c\":[\"Read\"]}]},"
                       "{\"t\":\"li\",\"c\":[{\"t\":\"a\",\"href\":\"https://ok.example/#\",\"c\":[\"  \"]},\" \"]},{\"t\":\"li\",\"c\":[{\"t\":\"em\",\"c\":[\" \"]}]}]},"
                       "{\"t\":\"p\",\"c\":[\"a\",{\"t\":\"strong\",\"c\":[\" \"]},\"b\"]}"),
                   {}, encoder);
  CHECK(r.ok && Validate(r.html).empty());
  CHECK(Count(Body(r.html), "<li>") == 1 && Count(Body(r.html), "<a ") == 1 && !Has(r.html, "<em>") && Has(r.html, "<p>a b</p>"));
  // a machine date shows as its day
  r = Write(Doc("\"x\"", ",\"published\":\"2002-09-27T23:32:58Z\""), {}, encoder);
  CHECK(r.ok && Has(r.html, "<time datetime=\"2002-09-27T23:32:58Z\">2002-09-27</time>"));
  // links to other pages open in new tabs; in-page ones don't
  r = Write(Doc("{\"t\":\"p\",\"c\":[{\"t\":\"a\",\"href\":\"#n\",\"c\":[\"in\"]},{\"t\":\"a\",\"href\":\"https://ok.example/\",\"c\":[\"out\"]}]},"
                "{\"t\":\"h2\",\"id\":\"n\",\"c\":[\"N\"]}"),
            {}, encoder);
  CHECK(Has(r.html, "<a href=\"#a1\">in</a>") && Has(r.html, "<a href=\"https://ok.example/\" target=\"_blank\" rel=\"noopener noreferrer\">out</a>"));
}

// The second review's findings, and the live test's blank paragraph.
void SecondReviewFindings() {
  FakeEncoder encoder;
  // Measuring counts a picture as kept (it writes no text then), so a later one is still measured, encoded and kept.
  Limits fifteen;
  fifteen.max_text = 15;
  Result r = Write(Doc("{\"t\":\"img\",\"src\":\"i1\",\"alt\":\"AAAAAAAAAA\"},{\"t\":\"img\",\"src\":\"i2\",\"alt\":\"second\"}"),
                   {MakeImage("i1", 50, 50), MakeImage("i2", 50, 50)}, encoder, fifteen);
  CHECK(r.ok && r.images == 2 && r.left_out == 0 && !Has(r.html, "Picture: second"));
  // Breaks in code spend the text budget, so the cap can cut them.
  std::string breaks;
  for (int k = 0; k < 800; ++k) breaks += "{\"t\":\"br\"},";
  Limits tight;
  tight.max_bytes = 4401;  // a page of the 800 breaks is about 4,500 bytes: step 4 cuts them like text
  r = Write(Doc("{\"t\":\"pre\",\"c\":[\"code\"," + breaks + "\"Z\"]}"), {}, encoder, tight);
  CHECK(r.ok && r.html.size() <= tight.max_bytes && Has(r.html, "code"));
  // A same-page link still matches after a "\" in the address is read as "/".
  r = Write("{\"v\":1,\"url\":\"https://example.com/a\\\\b\",\"title\":\"t\",\"capturedAt\":1,\"blocks\":[{\"t\":\"p\",\"c\":[{\"t\":\"a\",\"href\":"
            "\"https://example.com/a\\\\b#intro\",\"c\":[\"to\"]}]},{\"t\":\"h2\",\"id\":\"intro\",\"c\":[\"Intro\"]}]}",
            {}, encoder);
  CHECK(r.ok && Has(r.html, "<a href=\"#a1\">to</a>") && Has(r.html, "<h2 id=\"a1\">Intro</h2>"));
  // "\" is "/" in the path only: a query keeps it.
  r = Write(Doc("{\"t\":\"a\",\"href\":\"https://example.com/se\\\\arch?q=a\\\\b#c\\\\d\",\"c\":[\"q\"]}"), {}, encoder);
  CHECK(r.ok && Has(r.html, "href=\"https://example.com/se/arch?q=a\\b#c\\d\""));
  // A cell's rowspan takes its columns in the next row too.
  std::string cells;
  for (int k = 0; k < 20; ++k) cells += std::string(k ? "," : "") + "{\"t\":\"td\",\"c\":[\"c\"]}";
  r = Write(Doc("{\"t\":\"table\",\"c\":[{\"t\":\"tr\",\"c\":[{\"t\":\"td\",\"colspan\":20,\"rowspan\":2,\"c\":[\"big\"]}]},{\"t\":\"tr\",\"c\":[" + cells +
                "]},{\"t\":\"tr\",\"c\":[" + cells + "]}]}"),
            {}, encoder);
  // each row writes at most 20 columns of its own; a rowspan from above adds at most as many again (third review: a carry over the rows
  // didn't match what a browser lays out)
  CHECK(r.ok && Count(r.html, "<td") == 41 && Has(r.html, "<td colspan=\"20\" rowspan=\"2\">big</td>"));
  CHECK(Validate(r.html).empty());
  // The host shown is the host opened: escapes of plain letters decoded, nothing taken off, anything else refused.
  r = Write("{\"v\":1,\"url\":\"https://%65xample.COM:8443/\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[\"x\",{\"t\":\"a\",\"href\":\"https://www.example.com/\","
            "\"c\":[\"w\"]},{\"t\":\"a\",\"href\":\"https://ex%C3%A4mple.com/\",\"c\":[\"idn\"]},{\"t\":\"a\",\"href\":\"https://a%2Fb.example/\",\"c\":[\"slash\"]}]}",
            {}, encoder);
  CHECK(r.ok && Has(r.html, "<title>example.com:8443</title>") && Has(r.html, "content=\"https://example.com:8443/\""));
  CHECK(Has(r.html, "href=\"https://www.example.com/\"") && !Has(r.html, "xn--") && !Has(r.html, "%C3%A4mple") && !Has(r.html, "a%2Fb"));
  CHECK(Write("{\"v\":1,\"url\":\"https://ex%C3%A4mple.com/\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[\"x\"]}", {}, encoder).error == "BAD_INPUT");
  // Spaces left by elements that wrote nothing are no paragraph, and the header's title looks past them.
  r = Write(Doc("{\"t\":\"div\",\"c\":[{\"t\":\"a\",\"href\":\"https://x.example/\",\"c\":[\"  \"]},\" \"]},{\"t\":\"h1\",\"c\":[\"The quiet return of RSS\"]},\"body\""),
            {}, encoder);
  CHECK(r.ok && !Has(Body(r.html), "<p> ") && !Has(Body(r.html), "<p></p>") && Count(r.html, "<h1>") == 1);
}

// The third review's findings.
void ThirdReviewFindings() {
  FakeEncoder encoder;
  // A host that ends in a number is an address: only its plain dotted form is written (anything else opens another address than it shows).
  for (const char* host : {"0127.0.0.1", "127.1", "0x7f.0.0.1", "2130706433", "192.168.1", "127.0.0.1.", "127%2e1", "1.2.3.4.5", "example.123",
                           "256.1.1.1", "01.2.3.4"}) {
    const std::string url = std::string("https://") + host + "/";
    CHECK(Write("{\"v\":1,\"url\":\"" + url + "\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[\"x\"]}", {}, encoder).error == "BAD_INPUT");
    const Result link = Write(Doc("{\"t\":\"a\",\"href\":\"" + url + "x\",\"c\":[\"addr\"]}"), {}, encoder);
    CHECK(link.ok && !Has(link.html, std::string("href=\"") + url));
  }
  Result r = Write("{\"v\":1,\"url\":\"https://127.0.0.1/\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[\"x\"]}", {}, encoder);
  CHECK(r.ok && Has(r.html, "<title>127.0.0.1</title>"));
  // Ports as a browser writes them: the default dropped, no leading zeros, nothing over 65535; IPv6 literals of a valid shape only.
  r = Write("{\"v\":1,\"url\":\"https://Example.com:443/page\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[\"x\",{\"t\":\"a\",\"href\":\"http://example.com:80/\","
            "\"c\":[\"a\"]},{\"t\":\"a\",\"href\":\"https://example.com:00080/\",\"c\":[\"b\"]},{\"t\":\"a\",\"href\":\"https://example.com:65536/\",\"c\":[\"c\"]},"
            "{\"t\":\"a\",\"href\":\"https://[::1]:8080/\",\"c\":[\"d\"]},{\"t\":\"a\",\"href\":\"https://[:::1]/\",\"c\":[\"e\"]},{\"t\":\"a\",\"href\":\"https://[]/\","
            "\"c\":[\"f\"]},{\"t\":\"a\",\"href\":\"https://[127.0.0.1]/\",\"c\":[\"g\"]},{\"t\":\"a\",\"href\":\"https://[1:2:3:4:5:6:7:8]/\",\"c\":[\"h\"]}]}",
            {}, encoder);
  CHECK(r.ok && Has(r.html, "<title>example.com</title>") && Has(r.html, "content=\"https://example.com/page\""));
  CHECK(Has(r.html, "href=\"http://example.com/\"") && Has(r.html, "href=\"https://example.com:80/\"") && !Has(r.html, "65536"));
  CHECK(Has(r.html, "href=\"https://[::1]:8080/\"") && Has(r.html, "href=\"https://[1:2:3:4:5:6:7:8]/\"") && !Has(r.html, "[:::1]") &&
        !Has(r.html, "[]") && !Has(r.html, "[127.0.0.1]"));
  // A same-page link that differs only by the default port is in the page.
  r = Write("{\"v\":1,\"url\":\"https://example.com:443/page\",\"title\":\"t\",\"capturedAt\":1,\"blocks\":[{\"t\":\"p\",\"c\":[{\"t\":\"a\",\"href\":"
            "\"https://example.com/page#intro\",\"c\":[\"to\"]}]},{\"t\":\"h2\",\"id\":\"intro\",\"c\":[\"Intro\"]}]}",
            {}, encoder);
  CHECK(r.ok && Has(r.html, "<a href=\"#a1\">to</a>") && Has(r.html, "<h2 id=\"a1\">Intro</h2>"));
  // A screenshot whose caption the text limit cut off is neither written nor counted.
  Limits five;
  five.max_text = 5;
  r = Write(Doc("\"hello\",{\"t\":\"shot\",\"src\":\"s1\",\"kind\":\"chart\",\"alt\":\"A long caption for the chart\"}"), {MakeImage("s1", 40, 30)}, encoder, five);
  CHECK(r.ok && r.shots == 0 && r.left_out == 0 && !Has(r.html, "<figure"));
}

// A user name or password stays out of the file wherever an address is written; a mail address and an "@" later in an address stay. A file an older
// writer kept one in is read without it.
void UserInformation() {
  FakeEncoder encoder;
  const Result r = Write(
      "{\"v\":1,\"url\":\"https://alice:hunter2@example.com/posts?x=1#top\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[{\"t\":\"p\",\"c\":["
      "{\"t\":\"a\",\"href\":\"https://bob:s3cret@example.org/a\",\"c\":[\"one\"]},"
      "{\"t\":\"a\",\"href\":\"HTTP://carol@127.0.0.1:8080/b\",\"c\":[\"two\"]},"
      "{\"t\":\"a\",\"href\":\"https://x:y@z@good.example/c\",\"c\":[\"three\"]},"
      "{\"t\":\"a\",\"href\":\"https://example.com/posts?x=1#h\",\"c\":[\"here\"]},"
      "{\"t\":\"a\",\"href\":\"https://dave:pw@example.com/posts?x=1#h\",\"c\":[\"here too\"]},"
      "{\"t\":\"a\",\"href\":\"mailto:erin@example.net\",\"c\":[\"mail\"]},"
      "{\"t\":\"a\",\"href\":\"https://example.net/path@v2?u=a@b\",\"c\":[\"kept\"]}]},"
      "{\"t\":\"h2\",\"id\":\"h\",\"c\":[\"H\"]},"
      "{\"t\":\"shot\",\"src\":\"s1\",\"kind\":\"video\",\"alt\":\"Clip\",\"href\":\"https://frank:pw2@video.example/watch\"}]}",
      {MakeImage("s1", 40, 30)}, encoder);
  CHECK(r.ok && Validate(r.html).empty());
  for (const char* secret : {"alice", "hunter2", "bob", "s3cret", "carol", "x:y", "dave", "frank", "pw2"}) CHECK(!Has(r.html, secret));
  CHECK(Has(r.html, "<meta name=\"crescent-source\" content=\"https://example.com/posts?x=1#top\">"));
  CHECK(Has(r.html, "href=\"https://example.org/a\"") && Has(r.html, "href=\"http://127.0.0.1:8080/b\""));
  CHECK(Has(r.html, "href=\"https://good.example/c\"") && Has(r.html, "href=\"https://video.example/watch\""));
  CHECK(Count(r.html, "<a href=\"#a1\">") == 2);  // the same page, with or without a user name
  CHECK(Has(r.html, "href=\"mailto:erin@example.net\"") && Has(r.html, "href=\"https://example.net/path@v2?u=a@b\""));
  auto source = [](const std::string& address) {
    return Inspect("<head><meta name=\"crescent-snapshot\" content=\"1.0\"><meta name=\"crescent-source\" content=\"" + address + "\"></head>").source;
  };
  CHECK(source("https://alice:hunter2@example.com/a?m=x@y#f@g") == "https://example.com/a?m=x@y#f@g");
  CHECK(source("http://u@h.example") == "http://h.example");
  CHECK(source("https://h.example/p@q") == "https://h.example/p@q");
  CHECK(source("mailto:a@b.example") == "mailto:a@b.example");
}

void InspectsFiles() {
  CHECK(!Inspect("").ok);
  CHECK(!Inspect("<html><head><title>x</title></head>").ok);
  const auto newer = Inspect("<!doctype html><html><head><meta name=\"crescent-snapshot\" content=\"2.3\"><title>a &amp; b</title></head>");
  CHECK(newer.ok && newer.major == 2 && newer.minor == 3 && !newer.can_show && newer.title == "a & b");
  const auto minor = Inspect("<head><meta name=\"crescent-snapshot\" content=\"1.7\"></head>");
  CHECK(minor.ok && minor.can_show && minor.minor == 7);
  CHECK(!Inspect("<head><meta name=\"crescent-snapshot\" content=\"1\"></head>").ok);
  CHECK(!Inspect("<head><meta name=\"crescent-snapshot\" content=\"x.0\"></head>").ok);
  CHECK(!Inspect("<head><meta name=\"crescent-snapshot\" content=\"1.0\">").ok);  // no end of head
}

void Base64Vectors() {
  using crescent::snapshot::Base64;
  CHECK(Base64("").empty());
  CHECK(Base64("f") == "Zg==");
  CHECK(Base64("fo") == "Zm8=");
  CHECK(Base64("foo") == "Zm9v");
  CHECK(Base64("foob") == "Zm9vYg==");
  CHECK(Base64("fooba") == "Zm9vYmE=");
  CHECK(Base64("foobar") == "Zm9vYmFy");
  CHECK(Base64(std::string("\xff\xfe\x00", 3)) == "//4A");
}

// ---- Random trees ----

class Random {
 public:
  explicit Random(unsigned seed) : engine_(seed) {}
  int Next(int n) { return static_cast<int>(engine_() % static_cast<unsigned>(n)); }
  bool Chance(int percent) { return Next(100) < percent; }

 private:
  std::mt19937 engine_;
};

std::string RandomText(Random& rnd) {
  static const char* kPieces[] = {"text", " ", "<", ">", "&", "\"", "'", "</p>", "<script>", "&amp;", "\\n", "\\u0000", "\\u0007", "\\r",
                                  "\\u0085", "\xC3\xA9", "\xE2\x80\xAE", "\xF0\x9F\x98\x80", "javascript:", "]]>", "-->", "<!--", "\\\\",
                                  "\\\"", "\\t", "\xEF\xBF\xBF"};
  std::string s = "\"";
  const int n = rnd.Next(6);
  for (int k = 0; k < n; ++k) s += kPieces[rnd.Next(sizeof kPieces / sizeof *kPieces)];
  return s + "\"";
}

std::string RandomNode(Random& rnd, int depth) {
  static const char* kNames[] = {"p", "h1", "h2", "h3", "h6", "blockquote", "section", "pre", "hr", "ul", "ol", "li", "dl", "dt", "dd", "table",
                                 "caption", "thead", "tbody", "tfoot", "tr", "th", "td", "figure", "figcaption", "details", "summary", "a", "em",
                                 "strong", "b", "i", "s", "sub", "sup", "small", "mark", "del", "ins", "kbd", "cite", "q", "time", "abbr",
                                 "code", "br", "img", "shot", "math", "mi", "mo", "mrow", "annotation", "semantics", "div", "span", "script",
                                 "style", "iframe", "svg", "video", "object", "template", "textarea", "title", "noscript", "xmp", "plaintext",
                                 "math\"", "P", "", "foreignObject", "annotation-xml"};
  static const char* kKeys[] = {"href", "src", "alt", "id", "lang", "dir", "start", "open", "datetime", "title", "colspan", "rowspan", "scope",
                                "syntax", "kind", "display", "mathvariant", "encoding", "style", "onclick", "class", "width", "stretchy"};
  static const char* kValues[] = {"\"https://ok.example/x\"", "\"#f1\"", "\"#f2\"", "\"https://example.com/posts/rss?x=1#f1\"",
                                  "\"javascript:alert(1)\"", "\"data:text/html,x\"", "\"i1\"", "\"i2\"", "\"s1\"", "\"s2\"", "\"f1\"", "\"f2\"",
                                  "\"en\"", "\"rtl\"", "\"block\"", "\"video\"", "\"application/x-tex\"", "\"bold\"", "true", "false", "3",
                                  "-5", "1000000000", "null", "[]", "{}", "\"2026-11-26T10:00:00Z\"", "\"x\\\" onload=\\\"y\"", "\"row\""};
  if (depth > 9 || rnd.Chance(30)) return RandomText(rnd);
  std::string s = "{\"t\":\"" + std::string(kNames[rnd.Next(sizeof kNames / sizeof *kNames)]) + "\"";
  const int attrs = rnd.Next(4);
  for (int k = 0; k < attrs; ++k)
    s += ",\"" + std::string(kKeys[rnd.Next(sizeof kKeys / sizeof *kKeys)]) + "\":" + kValues[rnd.Next(sizeof kValues / sizeof *kValues)];
  if (rnd.Chance(85)) {
    s += ",\"c\":[";
    const int n = rnd.Next(5);
    for (int k = 0; k < n; ++k) s += (k ? "," : "") + RandomNode(rnd, depth + 1);
    s += "]";
  }
  return s + "}";
}

void RandomTrees(unsigned seed) {
  Random rnd(seed);
  std::string blocks;
  const int n = 1 + rnd.Next(12);
  for (int k = 0; k < n; ++k) blocks += (k ? "," : "") + RandomNode(rnd, 0);
  FakeEncoder encoder;
  Limits limits;
  if (rnd.Chance(20)) limits.max_text = 1 + rnd.Next(40);
  if (rnd.Chance(10)) limits.max_depth = 1 + rnd.Next(4);
  // sometimes duplicate keys (the parser refuses them) arise from the random attributes: such inputs are BAD_INPUT, which is fine
  const Result r = Write(Doc(blocks), {MakeImage("i1", 50, 40), MakeImage("s1", 60, 30, ImageKind::kGraphic)}, encoder, limits);
  if (!r.ok) {
    CHECK(r.error == "BAD_INPUT" || r.error == "NO_CONTENT");
    return;
  }
  const std::string problem = Validate(r.html);
  Check(problem.empty(), "random tree validates", __LINE__);
  if (!problem.empty()) std::fprintf(stderr, "  seed %u: %s\n", seed, problem.c_str());
  CHECK(!Has(r.html, "<script") && !Has(r.html, "<iframe") && !Has(r.html, "<style>body") && !Has(r.html, "<textarea"));  // attributes: Validate
  CHECK(r.text <= limits.max_text);
}

}  // namespace

int main() {
  WritesAnArticle();
  Refuses();
  EscapesWhatThePageSays();
  KeepsTheLimits();
  LeftOutByTheCaller();
  FitsTheCap();
  Anchors();
  Deep();
  ReviewFindings();
  LiveFindings();
  SecondReviewFindings();
  ThirdReviewFindings();
  UserInformation();
  InspectsFiles();
  Base64Vectors();
  const char* seeds = std::getenv("CRESCENT_SNAPSHOT_SEEDS");
  const int count = seeds ? std::atoi(seeds) : 2000;
  for (int s = 1; s <= count; ++s) RandomTrees(static_cast<unsigned>(s));
  if (g_failures) {
    std::fprintf(stderr, "SNAPSHOT_FAIL: %d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("SNAPSHOT_PASS\n%d checks, 0 failures\n", g_checks);  // the last line is what tools/chromium-sync-core-smoke.py reads
  return 0;
}
