// Copyright 2026 Crescent Authors. MIT License.
// Theme templates (see theme_template.h).
#include "native/core/config/theme_template.h"

#include <algorithm>
#include <utility>

#include "native/core/config/internal.h"
#include "native/core/config/theme_palette.h"

namespace crescent::config {

TemplateColours::TemplateColours() = default;
TemplateColours::TemplateColours(const TemplateColours&) = default;
TemplateColours::TemplateColours(TemplateColours&&) = default;
TemplateColours& TemplateColours::operator=(const TemplateColours&) = default;
TemplateColours& TemplateColours::operator=(TemplateColours&&) = default;
TemplateColours::~TemplateColours() = default;

TemplateLook::TemplateLook() = default;
TemplateLook::TemplateLook(const TemplateLook&) = default;
TemplateLook::TemplateLook(TemplateLook&&) = default;
TemplateLook& TemplateLook::operator=(const TemplateLook&) = default;
TemplateLook& TemplateLook::operator=(TemplateLook&&) = default;
TemplateLook::~TemplateLook() = default;

RenderedTemplate::RenderedTemplate() = default;
RenderedTemplate::RenderedTemplate(const RenderedTemplate&) = default;
RenderedTemplate::RenderedTemplate(RenderedTemplate&&) = default;
RenderedTemplate& RenderedTemplate::operator=(const RenderedTemplate&) = default;
RenderedTemplate& RenderedTemplate::operator=(RenderedTemplate&&) = default;
RenderedTemplate::~RenderedTemplate() = default;

ThemeTemplateFiles::ThemeTemplateFiles() = default;
ThemeTemplateFiles::ThemeTemplateFiles(const ThemeTemplateFiles&) = default;
ThemeTemplateFiles::ThemeTemplateFiles(ThemeTemplateFiles&&) = default;
ThemeTemplateFiles& ThemeTemplateFiles::operator=(const ThemeTemplateFiles&) = default;
ThemeTemplateFiles& ThemeTemplateFiles::operator=(ThemeTemplateFiles&&) = default;
ThemeTemplateFiles::~ThemeTemplateFiles() = default;

namespace {

using Colors = std::map<std::string, uint32_t, std::less<>>;

constexpr uint32_t kOpaque = 0xFF000000u;
constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";
// The most digits an amount of a mix is written with.
constexpr size_t kMaxAmountDigits = 12;
// How much of a file name a warning shows before it cuts.
constexpr size_t kShownBytes = 40;
// mix, two colours and an amount.
constexpr size_t kMixWords = 4;
constexpr char kTooLarge[] = "the output is larger than 1 MiB";
// What a colour is written to, big enough for the longest form, 255,255,255. The name is never copied: it can be any length.
using ColourText = std::array<char, 16>;

// `color` as it shows on `behind`.
uint32_t Over(uint32_t color, uint32_t behind) { return MixThemeColorParts(behind, color, color >> 24, 255); }

// The window's colours, every one of kTemplateTokens, opaque.
Colors OpaqueTokens(const TemplateLook& look) {
  Colors given;
  for (const TokenValue& token : look.colors) given[token.name] = token.color;
  Colors out;
  // What the others are laid over; the loop gives page_top itself its final form.
  out["page_top"] = given["page_top"];
  for (const TemplateToken& token : kTemplateTokens) {
    const uint32_t color = given[std::string(token.name)];
    if (token.behind.empty()) {
      out[std::string(token.name)] = color | kOpaque;
    } else {
      out[std::string(token.name)] = Over(color, token.behind == kWindowSurface ? kWindowBackdrop : out[std::string(token.behind)]);
    }
  }
  // A sidebar of two colours has no middle stop.
  if ((given["sidebar_middle"] >> 24) == 0) out["sidebar_middle"] = MixThemeColor(out["sidebar_top"], out["sidebar_bottom"], 50);
  return out;
}

void AddHues(Colors* colors, bool light) {
  // Only what is missing. A palette with a yellow has an orange already (Omarchy's rule, ReadPalette).
  for (const TemplateHue& hue : kTemplateHues) colors->emplace(std::string(hue.name), light ? hue.light : hue.dark);
}

std::string Hex(uint32_t color) {
  constexpr std::string_view kDigits = "0123456789abcdef";
  std::string out = "#";
  for (int shift = 20; shift >= 0; shift -= 4) out.push_back(kDigits[(color >> shift) & 0xF]);
  return out;
}

std::string Rgb(uint32_t color) {
  return std::to_string((color >> 16) & 0xFF) + "," + std::to_string((color >> 8) & 0xFF) + "," + std::to_string(color & 0xFF);
}

enum class Form { kHex, kStrip, kRgb };

std::string Written(uint32_t color, Form form) {
  if (form == Form::kRgb) return Rgb(color);
  return form == Form::kStrip ? Hex(color).substr(1) : Hex(color);
}

// "15%", "15" or "0.15" as `part` of `whole`, as Omarchy reads them: without a percent sign, up to 1 is a fraction. False for anything else, or past 100%.
bool ReadAmount(std::string_view text, uint64_t* part, uint64_t* whole) {
  const bool percent = text.ends_with('%');
  if (percent) text.remove_suffix(1);
  uint64_t value = 0, scale = 1;
  size_t digits = 0;
  bool point = false, digit_last = false;
  for (char c : text) {
    if (c >= '0' && c <= '9') {
      if (++digits > kMaxAmountDigits) return false;
      value = value * 10 + static_cast<uint64_t>(c - '0');
      if (point) scale *= 10;
      digit_last = true;
    } else if (c == '.' && digit_last && !point) {
      point = true;
      digit_last = false;
    } else {
      return false;
    }
  }
  if (!digit_last) return false;
  *part = value;
  *whole = !percent && value <= scale ? scale : scale * 100;
  return *part <= *whole;
}

// The words of a placeholder, up to one more than a mix takes: enough to tell that there are too many, however long it is.
struct Words {
  std::array<std::string_view, kMixWords + 1> word;
  size_t count = 0;
};
Words Split(std::string_view text) {
  Words words;
  for (size_t at = text.find_first_not_of(" \t"); at != std::string_view::npos && words.count < words.word.size();) {
    const size_t end = std::min(text.find_first_of(" \t", at), text.size());
    words.word[words.count++] = text.substr(at, end - at);
    at = text.find_first_not_of(" \t", end);
  }
  return words;
}

std::string_view Trimmed(std::string_view text) {
  const size_t first = text.find_first_not_of(" \t");
  return first == std::string_view::npos ? std::string_view() : text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

// What a placeholder gives, not yet copied anywhere: `text`, or the theme's name, as it is or as a JSON string.
struct Value {
  std::string_view text;  // a word of Crescent's, or a colour in Fill's `own`
  bool name = false;
  bool json = false;  // the name as a JSON string
};

// How long the UTF-8 character that starts with `lead` is, in text that has been found to be UTF-8.
size_t LengthFrom(unsigned char lead) { return lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4; }

// What looking at one character of text that may not be UTF-8 found.
struct Character {
  uint32_t code = 0;
  size_t length = 0;  // in bytes; 0 where it is no character
  size_t read = 1;    // the bytes looked at to tell
};

// The UTF-8 character at text[at], decided in one pass and strictly (no overlongs, no surrogates, nothing above U+10FFFF). Each byte is looked at once, and
// the first that cannot be is the last: a second byte out of its range (E0 takes A0 to BF, ED 80 to 9F, F0 90 to BF, F4 80 to 8F) fails at once.
Character CharacterAt(std::string_view text, size_t at) {
  Character found;
  const unsigned char lead = static_cast<unsigned char>(text[at]);
  if (lead < 0x80) {
    found.code = lead;
    found.length = 1;
    return found;
  }
  if (lead < 0xC2 || lead > 0xF4) return found;
  const size_t length = LengthFrom(lead);
  unsigned char low = 0x80;
  unsigned char high = 0xBF;
  if (lead == 0xE0) low = 0xA0;
  if (lead == 0xED) high = 0x9F;
  if (lead == 0xF0) low = 0x90;
  if (lead == 0xF4) high = 0x8F;
  found.code = lead & (0x7Fu >> length);
  for (size_t i = 1; i < length; ++i) {
    if (at + i >= text.size()) return found;
    const unsigned char next = static_cast<unsigned char>(text[at + i]);
    found.read = i + 1;
    if (next < (i == 1 ? low : 0x80) || next > (i == 1 ? high : 0xBF)) return found;
    found.code = (found.code << 6) | (next & 0x3Fu);
  }
  found.length = length;
  return found;
}

// One character inside a JSON string: its length there, and it appended to `out` where that is not null. A control character, C1 included, is written \u00xx.
size_t JsonCharacter(std::string_view character, std::string* out) {
  constexpr std::string_view kDigits = "0123456789abcdef";
  unsigned char code = static_cast<unsigned char>(character[0]);
  // A C1 control is the two bytes C2 80 to C2 9F.
  const bool c1 = code == 0xC2 && static_cast<unsigned char>(character[1]) < 0xA0;
  if (c1) code = static_cast<unsigned char>(character[1]);
  const std::array<char, 6> escape = {'\\', 'u', '0', '0', kDigits[code >> 4], kDigits[code & 0xF]};
  std::string_view written = character;
  if (c1 || code < 0x20 || code == 0x7F) {
    written = std::string_view(escape.data(), escape.size());
  } else if (code == '"') {
    written = "\\\"";
  } else if (code == '\\') {
    written = "\\\\";
  }
  if (out) out->append(written);
  return written.size();
}

// `text`, which has been found to be UTF-8 (by LookAt), appended to `out` as a JSON string, quotes and all. It is not checked again.
void AppendJson(std::string_view text, std::string* out) {
  out->push_back('"');
  for (size_t at = 0; at < text.size();) {
    const size_t length = LengthFrom(static_cast<unsigned char>(text[at]));
    JsonCharacter(text.substr(at, length), out);
    at += length;
  }
  out->push_back('"');
}

enum class NameLook { kFits, kTooLong, kNotUtf8 };

// Goes over the name once and no further than it has to: to its end, to its first broken byte, or to where it is sure to take more than `room` bytes of output.
// That is sure once what it has given so far, with a byte for each byte still to come, is more. With `json` it is measured as a JSON string. *length gets
// what it takes where it fits; the bytes looked at are added to *read.
NameLook LookAt(std::string_view name, bool json, size_t room, size_t* length, size_t* read) {
  *length = json ? 2 : 0;  // the quotes
  for (size_t at = 0;;) {
    if (*length > room || name.size() - at > room - *length) return NameLook::kTooLong;
    if (at == name.size()) return NameLook::kFits;
    const Character found = CharacterAt(name, at);
    *read += found.read;
    if (found.length == 0) return NameLook::kNotUtf8;
    *length += json ? JsonCharacter(name.substr(at, found.length), nullptr) : found.length;
    at += found.length;
  }
}

void Keep(std::string_view written, ColourText* own, Value* value) {
  std::copy(written.begin(), written.end(), own->begin());
  value->text = std::string_view(own->data(), written.size());
}

// What one placeholder holds gives. A colour is written to `own`. False with `problem`.
bool Fill(std::string_view inside, const TemplateColours& colours, ColourText* own, Value* value, std::string* problem) {
  const Words words = Split(inside);
  if (words.count == 0) {
    *problem = "{{ }} holds nothing";
    return false;
  }
  const std::string_view first = words.word.front();
  if (first == "mix" || first == "mix_strip" || first == "mix_rgb") {
    if (words.count != kMixWords) {
      *problem = "mix takes two colours and an amount, as in {{ mix background foreground 15% }}";
      return false;
    }
    std::array<uint32_t, 2> ends = {0, 0};
    for (size_t i = 0; i < ends.size(); ++i) {
      const auto found = colours.colors.find(words.word[i + 1]);
      if (found == colours.colors.end()) {
        *problem = "there is no colour called " + QuoteThemeText(words.word[i + 1]);
        return false;
      }
      ends[i] = found->second;
    }
    uint64_t part = 0, whole = 1;
    if (!ReadAmount(words.word[3], &part, &whole)) {
      *problem = QuoteThemeText(words.word[3]) + " is not an amount from 0% to 100%";
      return false;
    }
    const Form form = first == "mix_strip" ? Form::kStrip : first == "mix_rgb" ? Form::kRgb : Form::kHex;
    Keep(Written(MixThemeColorParts(ends[0], ends[1], part, whole), form), own, value);
    return true;
  }
  if (words.count != 1) {
    *problem = QuoteThemeText(Trimmed(inside)) + " is not a placeholder: write one name, or mix with two colours and an amount";
    return false;
  }
  if (first == "mode" || first == "theme_type") {
    value->text = colours.light ? "light" : "dark";
    return true;
  }
  if (first == "name" || first == "name_json") {
    value->name = true;
    value->json = first == "name_json";
    return true;
  }
  Form form = Form::kHex;
  auto found = colours.colors.find(first);
  if (found == colours.colors.end()) {
    for (const auto& [suffix, suffix_form] : {std::pair<std::string_view, Form>{"_strip", Form::kStrip}, {"_rgb", Form::kRgb}}) {
      if (!first.ends_with(suffix)) continue;
      found = colours.colors.find(first.substr(0, first.size() - suffix.size()));
      form = suffix_form;
      break;
    }
  }
  if (found == colours.colors.end()) {
    *problem = "there is no colour or value called " + QuoteThemeText(first);
    return false;
  }
  Keep(Written(found->second, form), own, value);
  return true;
}

TemplateError ErrorAt(std::string_view text, size_t offset, std::string message) {
  TemplateError error;
  error.line = 1;
  error.column = 1;
  size_t at = text.starts_with(kByteOrderMark) ? kByteOrderMark.size() : 0;
  for (; at < offset; ++at) {
    if (text[at] == '\n') {
      ++error.line;
      error.column = 1;
    } else if ((static_cast<unsigned char>(text[at]) & 0xC0) != 0x80) {
      ++error.column;
    }
  }
  error.message = std::move(message);
  return error;
}

// What has been found out about the name: the first pass looks, and the second knows.
struct NameFacts {
  bool utf8 = false;     // it has been checked
  size_t json_size = 0;  // its length as a JSON string, which is never 0; 0 before it is measured
};

// Goes through the template once, adding up in *size the length of the output and, where `out` is not null, writing it. The length never passes
// kMaxThemeTemplateOutputBytes. False at the first mistake, with where it is and why.
bool Expand(std::string_view text, const TemplateColours& colours, std::string* out, NameFacts* facts, RenderStats* stats, size_t* size, size_t* bad,
            std::string* problem) {
  *size = 0;
  auto fail = [&](size_t offset, std::string message) {
    *bad = offset;
    *problem = std::move(message);
    return false;
  };
  // Counts `length` more bytes of output, unless they would not fit.
  auto take = [&](size_t length) {
    if (length > kMaxThemeTemplateOutputBytes - *size) return false;
    *size += length;
    return true;
  };
  auto put = [&](std::string_view piece) {
    if (!take(piece.size())) return false;
    if (out) out->append(piece);
    return true;
  };

  size_t at = 0;
  while (at < text.size()) {
    const size_t next = std::min(text.find_first_of("\\{", at), text.size());
    const size_t room = kMaxThemeTemplateOutputBytes - *size;
    if (!put(text.substr(at, next - at))) {
      // The first character that does not fit, from its first byte.
      size_t over = at + room;
      while ((static_cast<unsigned char>(text[over]) & 0xC0) == 0x80) --over;
      return fail(over, kTooLarge);
    }
    const std::string_view rest = text.substr(next);
    if (rest.starts_with("\\{{")) {
      // The brace that does not fit: the first of the two, or with room for one the second.
      const size_t left = kMaxThemeTemplateOutputBytes - *size;
      if (!put("{{")) return fail(next + 1 + left, kTooLarge);
      at = next + 3;
    } else if (rest.starts_with("{{") && !rest.starts_with("{{{")) {
      // The }} that closes it, on this line and before another {{.
      size_t end = next + 2;
      for (; end < text.size() && text[end] != '\n'; ++end) {
        const std::string_view here = text.substr(end);
        if (here.starts_with("}}") || here.starts_with("{{")) break;
      }
      if (!text.substr(end).starts_with("}}")) return fail(next, "this {{ has no }} on its line (write \\{{ for a {{ of its own)");
      ColourText own = {};
      std::string why;
      Value value;
      if (!Fill(text.substr(next + 2, end - next - 2), colours, &own, &value, &why)) return fail(next, std::move(why));
      size_t length = value.text.size();
      if (value.name) {
        // The name can be any length. It is looked at once for what is asked of it, and only as far as it could still fit.
        if (value.json ? facts->json_size == 0 : !facts->utf8) {
          size_t measured = 0;
          const NameLook look = LookAt(colours.name, value.json, kMaxThemeTemplateOutputBytes - *size, &measured, &stats->name_checked);
          if (look == NameLook::kTooLong) return fail(next, kTooLarge);
          if (look == NameLook::kNotUtf8) return fail(next, "the theme's name is not UTF-8 text");
          facts->utf8 = true;
          if (value.json) facts->json_size = measured;
        }
        length = value.json ? facts->json_size : colours.name.size();
      }
      if (!take(length)) return fail(next, kTooLarge);
      if (out && value.json) {
        AppendJson(colours.name, out);
      } else if (out) {
        out->append(value.name ? std::string_view(colours.name) : value.text);
      }
      at = end + 2;
    } else {
      if (!put(rest.substr(0, 1))) return fail(next, kTooLarge);
      at = next + 1;
    }
  }
  return true;
}

// The controls and the format characters of Unicode: none of them belongs in the name of a file.
struct CodeRange {
  uint32_t first;
  uint32_t last;
};
constexpr std::array<CodeRange, 22> kControlsAndFormats = {{
    {0x0000, 0x001F},   {0x007F, 0x009F},   {0x00AD, 0x00AD},   {0x0600, 0x0605},   {0x061C, 0x061C},   {0x06DD, 0x06DD},
    {0x070F, 0x070F},   {0x0890, 0x0891},   {0x08E2, 0x08E2},   {0x180E, 0x180E},   {0x200B, 0x200F},   {0x202A, 0x202E},
    {0x2060, 0x2064},   {0x2066, 0x206F},   {0xFEFF, 0xFEFF},   {0xFFF9, 0xFFFB},   {0x110BD, 0x110BD}, {0x110CD, 0x110CD},
    {0x13430, 0x1343F}, {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A}, {0xE0000, 0xE007F},
}};

// The code point at text[at] and its length in bytes; `text` is UTF-8.
uint32_t CodePointAt(std::string_view text, size_t at, size_t* length) {
  const unsigned char lead = static_cast<unsigned char>(text[at]);
  *length = LengthFrom(lead);
  uint32_t code = *length == 1 ? lead : lead & (0x7Fu >> *length);
  for (size_t i = 1; i < *length; ++i) code = (code << 6) | (static_cast<unsigned char>(text[at + i]) & 0x3F);
  return code;
}

bool IsControlOrFormat(uint32_t code) {
  for (const CodeRange& range : kControlsAndFormats) {
    if (code >= range.first && code <= range.last) return true;
  }
  return false;
}

// `text` is UTF-8.
bool HasControlOrFormat(std::string_view text) {
  for (size_t at = 0; at < text.size();) {
    size_t length = 0;
    if (IsControlOrFormat(CodePointAt(text, at, &length))) return true;
    at += length;
  }
  return false;
}

std::string AsciiLower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

// Whether Windows opens a device for this name, whatever extension it has: CON, PRN, AUX, NUL, CONIN$, CONOUT$, and COM or LPT with a digit.
bool IsWindowsDevice(std::string_view name) {
  std::string_view stem = name.substr(0, name.find('.'));
  while (stem.ends_with(' ')) stem.remove_suffix(1);
  const std::string lower = AsciiLower(stem);
  for (std::string_view device : {"con", "prn", "aux", "nul", "conin$", "conout$"}) {
    if (lower == device) return true;
  }
  if (!lower.starts_with("com") && !lower.starts_with("lpt")) return false;
  const std::string_view number = std::string_view(lower).substr(3);
  // The superscripts one, two and three count as digits there.
  return (number.size() == 1 && number.front() >= '0' && number.front() <= '9') || number == "\xC2\xB9" || number == "\xC2\xB2" || number == "\xC2\xB3";
}

// A name for a warning, in quotes and cut after kShownBytes, only between whole characters or escapes. It is UTF-8 even where the file's is not (each byte
// that is part of no character shows as ?), and a control, format or line separator character is written out as \u{XXXX}, never as it is.
std::string Shown(std::string_view name) {
  std::string shown = "\"";
  for (size_t at = 0; at < name.size();) {
    if (shown.size() > kShownBytes) {
      shown += "\xE2\x80\xA6";  // an ellipsis
      break;
    }
    const Character found = CharacterAt(name, at);
    size_t length = found.length;
    const uint32_t code = found.code;
    if (length == 0) {
      length = 1;
      shown.push_back('?');
    } else if (IsControlOrFormat(code) || code == 0x2028 || code == 0x2029) {
      constexpr std::string_view kDigits = "0123456789ABCDEF";
      shown += "\\u{";
      int shift = 12;
      while ((code >> shift) > 0xF) shift += 4;
      for (; shift >= 0; shift -= 4) shown.push_back(kDigits[(code >> shift) & 0xF]);
      shown.push_back('}');
    } else {
      shown.append(name.substr(at, length));
    }
    at += length;
  }
  shown.push_back('"');
  return shown;
}

}  // namespace

TemplateColours MakeTemplateColours(const TemplateLook& look, const std::optional<PaletteTheme>& palette) {
  TemplateColours out;
  out.light = look.light;
  out.name = look.name;
  Colors tokens = OpaqueTokens(look);
  Colors& names = out.colors;
  if (palette) {
    names = PaletteNames(PaletteInMode(*palette, look.light));
  } else {
    names = {{"background", tokens["page_top"]},
             {"dark_background", tokens["page_bottom"]},
             {"lighter_background", tokens["panel"]},
             {"foreground", tokens["text"]},
             {"dark_foreground", tokens["text_dim"]},
             {"muted", tokens["separator"]},
             {"selection", tokens["tab_selected"]},
             {"accent", tokens["accent"]}};
  }
  AddHues(&names, look.light);
  FillPaletteColors(&names);
  for (const auto& [name, color] : tokens) names[std::string(kTemplateTokenPrefix) + name] = color;
  return out;
}

RenderedTemplate RenderTemplate(std::string_view text, const TemplateColours& colours, RenderStats* stats) {
  RenderedTemplate result;
  RenderStats cost;
  auto fail = [&](size_t offset, std::string message) {
    cost.written = result.output.size();
    if (stats) *stats = cost;
    result.error = ErrorAt(text, offset, std::move(message));
    return result;
  };
  if (text.size() > kMaxThemeTemplateBytes) return fail(0, "the template is larger than 256 KiB");
  size_t bad = 0;
  if (!internal::ValidUtf8(text, &bad)) return fail(bad, "the template is not UTF-8 text");

  // Measured first, so that a template that does not fit writes nothing, and then written into room asked for once.
  NameFacts facts;
  size_t size = 0;
  std::string problem;
  if (!Expand(text, colours, nullptr, &facts, &cost, &size, &bad, &problem)) return fail(bad, std::move(problem));
  result.output.reserve(size);
  Expand(text, colours, &result.output, &facts, &cost, &size, &bad, &problem);
  cost.reserved = result.output.capacity();
  cost.written = result.output.size();
  if (stats) *stats = cost;
  result.ok = true;
  return result;
}

std::optional<std::string> ThemeTemplateOutputName(std::string_view file_name) {
  if (!file_name.ends_with(kThemeTemplateSuffix) || file_name.front() == '.') return std::nullopt;
  const std::string_view name = file_name.substr(0, file_name.size() - kThemeTemplateSuffix.size());
  // Path separators, and the others Windows keeps for itself.
  if (!internal::ValidUtf8(name) || HasControlOrFormat(name) || name.find_first_of("/\\:<>\"|?*") != std::string_view::npos) return std::nullopt;
  // Windows drops a dot or a space at the end, so the name would be another file's.
  if (name.ends_with('.') || name.ends_with(' ') || IsWindowsDevice(name)) return std::nullopt;
  return std::string(name);
}

ThemeTemplateFiles SelectThemeTemplates(std::vector<std::string> file_names) {
  std::sort(file_names.begin(), file_names.end());
  ThemeTemplateFiles files;
  auto warn = [&](std::string line) {
    if (files.warnings.size() < kMaxThemeWarnings) {
      files.warnings.push_back(std::move(line));
    } else {
      ++files.more_warnings;
    }
  };
  // The files taken, by their output names with ASCII letters lowered.
  std::map<std::string, std::string, std::less<>> taken;
  for (std::string& name : file_names) {
    const std::optional<std::string> output = ThemeTemplateOutputName(name);
    if (!output) {
      // Another kind of file, or a hidden one, is nobody's mistake.
      if (name.ends_with(kThemeTemplateSuffix) && name.front() != '.') warn(Shown(name) + " is left out: without .tpl it is not a safe file name");
      continue;
    }
    const auto [first, is_new] = taken.emplace(AsciiLower(*output), name);
    if (!is_new) {
      warn(Shown(name) + " is left out: it would write the same file as " + Shown(first->second));
      continue;
    }
    (files.read.size() < kMaxThemeTemplates ? files.read : files.over).push_back(std::move(name));
  }
  return files;
}

}  // namespace crescent::config
