// Copyright 2026 Crescent Authors. MIT License.
// Boosts: a per-site look and behaviour layer. A Boost belongs to one Profile and one site (an exact host such as docs.example.com) and, while it is on, changes how that
// site's pages look in that Profile's tabs: a colour (tint or invert), a font, a text size, upper or lower case, elements the person zapped, their own CSS, and their own
// script. This header holds every rule that needs no browser: what a stored Boost may contain (checked when it is read and again before it is written), the list
// operations, the stylesheet a Boost makes, and the text of the scripts the browser injects. It uses only the standard library, so boost_smoke checks it without Chromium.
// boost_store.h reads and writes the preference; boost_engine.cc injects; boost_views.cc and boost_editor.cc are the page and the editor.
//
// Boosts are local to the computer: the preference is never synced and never written to an export (docs/implementation-status.md, "Boosts").
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::boost {

// The Profile preference: a list of records (boost_store.h has their keys).
inline constexpr char kBoostsPref[] = "crescent.boosts";

inline constexpr size_t kMaxBoosts = 200;
inline constexpr size_t kMaxCodeBytes = 64 * 1024;  // each of the CSS and the script
inline constexpr size_t kMaxZapped = 500;
// All of a Profile's Boosts together: the CSS, the script and the zapped selectors of every record add up to at most this many bytes. (200 records of two 64 KiB code fields
// could be 25 MiB in the Preferences file, which the phone-sync collector treats as unreadable above 16 MiB; one MiB is far more than anyone writes by hand.)
inline constexpr size_t kMaxTotalPayloadBytes = 1024 * 1024;
inline constexpr size_t kMaxSelectorChars = 512;
inline constexpr size_t kMaxNameChars = 60;
// How many picks the zap picker holds for the next poll, and gives at most in one answer: a page cannot flood the editor.
inline constexpr size_t kMaxPickQueue = 64;
inline constexpr size_t kMaxHostChars = 253;
inline constexpr char kDefaultName[] = "My Boost";
inline constexpr int kDefaultScalePercent = 100;
inline constexpr double kDefaultHue = 210;
inline constexpr double kDefaultSaturation = 0.5;

enum class ColorMode { kOff, kTint, kInvert };
enum class TextCase { kNone, kUpper, kLower };

struct Boost {
  std::string id;  // a lowercase UUID
  std::string name = kDefaultName;
  std::string host;  // lowercase ASCII, as a URL spells it (punycode for other scripts)
  bool enabled = true;
  int64_t created_ms = 0;
  ColorMode color_mode = ColorMode::kOff;
  double hue = kDefaultHue;                    // degrees, 0 to 360
  double saturation = kDefaultSaturation;      // 0 to 1
  std::string font;                            // "" or a name from Fonts()
  int font_scale_percent = kDefaultScalePercent;
  TextCase text_case = TextCase::kNone;
  std::vector<std::string> zapped;             // CSS selectors, hidden
  std::string css;
  std::string js;
};

inline bool operator==(const Boost& a, const Boost& b) {
  return a.id == b.id && a.name == b.name && a.host == b.host && a.enabled == b.enabled && a.created_ms == b.created_ms && a.color_mode == b.color_mode && a.hue == b.hue &&
         a.saturation == b.saturation && a.font == b.font && a.font_scale_percent == b.font_scale_percent && a.text_case == b.text_case && a.zapped == b.zapped && a.css == b.css &&
         a.js == b.js;
}

// ---- Words in the stored record -------------------------------------------------------------------------------------------------------------------------------------

inline const char* ModeName(ColorMode mode) {
  switch (mode) {
    case ColorMode::kTint: return "tint";
    case ColorMode::kInvert: return "invert";
    case ColorMode::kOff: break;
  }
  return "off";
}
inline bool ParseMode(std::string_view text, ColorMode* out) {
  if (text == "off") *out = ColorMode::kOff;
  else if (text == "tint") *out = ColorMode::kTint;
  else if (text == "invert") *out = ColorMode::kInvert;
  else return false;
  return true;
}
inline const char* CaseName(TextCase value) {
  switch (value) {
    case TextCase::kUpper: return "upper";
    case TextCase::kLower: return "lower";
    case TextCase::kNone: break;
  }
  return "";
}
inline bool ParseCase(std::string_view text, TextCase* out) {
  if (text.empty()) *out = TextCase::kNone;
  else if (text == "upper") *out = TextCase::kUpper;
  else if (text == "lower") *out = TextCase::kLower;
  else return false;
  return true;
}

// The sizes the Size button cycles through, and the next after `percent` (an unknown value starts again at 100).
inline constexpr std::array<int, 5> kScaleSteps = {90, 100, 110, 125, 150};
inline const std::array<int, 5>& ScaleSteps() { return kScaleSteps; }
inline bool IsKnownScale(int percent) {
  const auto& steps = ScaleSteps();
  return std::find(steps.begin(), steps.end(), percent) != steps.end();
}
inline int NextScale(int percent) {
  switch (percent) {
    case 100: return 110;
    case 110: return 125;
    case 125: return 150;
    case 150: return 90;
    default: return 100;
  }
}
inline TextCase NextCase(TextCase value) {
  switch (value) {
    case TextCase::kNone: return TextCase::kUpper;
    case TextCase::kUpper: return TextCase::kLower;
    case TextCase::kLower: break;
  }
  return TextCase::kNone;
}

// ---- Fonts ----------------------------------------------------------------------------------------------------------------------------------------------------------

// The fixed list the editor shows as "Aa" tiles. `key` is what is stored; `stack` is the CSS the page gets (each stack ends in a generic family, so a computer without
// the first ones falls back silently); `preview` is the family the tile's "Aa" is drawn in on this computer ("" is the interface font).
struct Font {
  const char* key;
  const char* stack;
  const char* preview;
};
inline constexpr std::array<Font, 18> kFonts = {{
      {"System UI", "system-ui, -apple-system, \"Segoe UI\", Roboto, sans-serif", ""},
      {"Serif", "\"Iowan Old Style\", \"Times New Roman\", Times, serif", "Times New Roman"},
      {"Monospace", "ui-monospace, Menlo, Consolas, \"DejaVu Sans Mono\", monospace", "Menlo"},
      {"Arial", "Arial, \"Liberation Sans\", Helvetica, sans-serif", "Arial"},
      {"Helvetica", "\"Helvetica Neue\", Helvetica, Arial, sans-serif", "Helvetica Neue"},
      {"Verdana", "Verdana, \"DejaVu Sans\", sans-serif", "Verdana"},
      {"Trebuchet MS", "\"Trebuchet MS\", \"Lucida Grande\", sans-serif", "Trebuchet MS"},
      {"Georgia", "Georgia, \"Times New Roman\", serif", "Georgia"},
      {"Times New Roman", "\"Times New Roman\", Times, \"Liberation Serif\", serif", "Times New Roman"},
      {"Palatino", "\"Palatino Linotype\", Palatino, \"Book Antiqua\", serif", "Palatino"},
      {"Garamond", "Garamond, \"EB Garamond\", Baskerville, serif", "Garamond"},
      {"Courier New", "\"Courier New\", Courier, \"Liberation Mono\", monospace", "Courier New"},
      {"Menlo", "Menlo, Monaco, Consolas, \"DejaVu Sans Mono\", monospace", "Menlo"},
      {"Futura", "Futura, \"Century Gothic\", \"Trebuchet MS\", sans-serif", "Futura"},
      {"Gill Sans", "\"Gill Sans\", \"Gill Sans MT\", Calibri, sans-serif", "Gill Sans"},
      {"Optima", "Optima, Candara, \"Segoe UI\", sans-serif", "Optima"},
      {"Avenir", "\"Avenir Next\", Avenir, \"Segoe UI\", sans-serif", "Avenir Next"},
      {"Comic Sans MS", "\"Comic Sans MS\", \"Chalkboard SE\", cursive", "Comic Sans MS"},
}};
inline const std::array<Font, 18>& Fonts() { return kFonts; }
inline const Font* FindFont(std::string_view key) {
  for (const Font& font : Fonts())
    if (key == font.key) return &font;
  return nullptr;
}

// ---- Checks on text -------------------------------------------------------------------------------------------------------------------------------------------------

// Strict UTF-8: no overlong forms, no surrogates, nothing above U+10FFFF. A preference value must be valid text.
inline bool IsValidUtf8(std::string_view text) {
  size_t i = 0;
  while (i < text.size()) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    size_t extra = 0;
    uint32_t code = 0, minimum = 0;
    if (c < 0x80) { ++i; continue; }
    if ((c & 0xE0) == 0xC0) { extra = 1; code = c & 0x1F; minimum = 0x80; }
    else if ((c & 0xF0) == 0xE0) { extra = 2; code = c & 0x0F; minimum = 0x800; }
    else if ((c & 0xF8) == 0xF0) { extra = 3; code = c & 0x07; minimum = 0x10000; }
    else return false;
    if (i + extra >= text.size()) return false;
    for (size_t k = 1; k <= extra; ++k) {
      const unsigned char next = static_cast<unsigned char>(text[i + k]);
      if ((next & 0xC0) != 0x80) return false;
      code = (code << 6) | (next & 0x3F);
    }
    if (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return false;
    i += extra + 1;
  }
  return true;
}

// How many characters (code points) valid UTF-8 text holds.
inline size_t CountChars(std::string_view text) {
  size_t count = 0;
  for (const char c : text)
    if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++count;
  return count;
}

// The first `limit` characters of valid UTF-8 text.
inline std::string TruncateChars(std::string_view text, size_t limit) {
  size_t count = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) {
      if (count == limit) return std::string(text.substr(0, i));
      ++count;
    }
  }
  return std::string(text);
}

inline bool IsControl(char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; }

// The text between the first and last non-blank character, with each run of blanks and control characters inside it one space.
inline std::string CleanName(std::string_view text) {
  std::string out;
  bool pending_space = false;
  for (const char c : text) {
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || IsControl(c)) {
      pending_space = !out.empty();
      continue;
    }
    if (pending_space) out.push_back(' ');
    pending_space = false;
    out.push_back(c);
  }
  return out;
}

// The name a Boost keeps: cleaned, at most kMaxNameChars characters, and "My Boost" when nothing is left.
inline std::string NameFrom(std::string_view text) {
  std::string name = IsValidUtf8(text) ? TruncateChars(CleanName(text), kMaxNameChars) : std::string();
  const size_t end = name.find_last_not_of(' ');
  name = end == std::string::npos ? std::string() : name.substr(0, end + 1);
  return name.empty() ? std::string(kDefaultName) : name;
}

inline bool IsHexDigit(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

// 8-4-4-4-12 lowercase hexadecimal digits.
inline bool IsValidId(std::string_view id) {
  if (id.size() != 36) return false;
  for (size_t i = 0; i < id.size(); ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (id[i] != '-') return false;
    } else if (!IsHexDigit(id[i])) {
      return false;
    }
  }
  return true;
}

// A host as GURL spells it: lowercase letters, digits, hyphens and dots; labels of 1 to 63 characters that neither start nor end with a hyphen; at most 253 characters.
// (A port, a path, an address in brackets or a trailing dot is not a host here.)
inline bool IsValidHost(std::string_view host) {
  if (host.empty() || host.size() > kMaxHostChars) return false;
  size_t label = 0;
  char previous = '.';
  for (const char c : host) {
    if (c == '.') {
      if (label == 0 || previous == '-') return false;
      label = 0;
    } else {
      const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
      if (!ok) return false;
      if (label == 0 && c == '-') return false;
      if (++label > 63) return false;
    }
    previous = c;
  }
  return label > 0 && previous != '-';
}

// A zapped element's CSS selector as the picker writes it (ids, classes, an nth-of-type path). Refused: nothing at all, a very long one, line breaks and other control
// characters, and anything that could end the rule early or start another (braces, a comment, an at-rule, markup).
inline bool IsUsableSelector(std::string_view selector) {
  if (selector.empty() || CountChars(selector) > kMaxSelectorChars || !IsValidUtf8(selector)) return false;
  if (selector.find_first_not_of(" \t") == std::string_view::npos) return false;
  for (const char c : selector)
    if (IsControl(c) || c == '{' || c == '}' || c == '<') return false;
  if (selector.find("/*") != std::string_view::npos || selector.find("*/") != std::string_view::npos) return false;
  if (selector.find('@') != std::string_view::npos || selector.find(';') != std::string_view::npos) return false;
  return true;
}

// ---- Whole records --------------------------------------------------------------------------------------------------------------------------------------------------

// True when the Boost may be stored as it is. The editor and the page keep every change inside these rules; a record that breaks them is refused when it is written.
inline bool IsValid(const Boost& b) {
  if (!IsValidId(b.id) || !IsValidHost(b.host)) return false;
  if (!IsValidUtf8(b.name) || b.name.empty() || CountChars(b.name) > kMaxNameChars || CleanName(b.name) != b.name) return false;
  if (b.created_ms < 0) return false;
  if (!std::isfinite(b.hue) || b.hue < 0 || b.hue > 360 || !std::isfinite(b.saturation) || b.saturation < 0 || b.saturation > 1) return false;
  if (!b.font.empty() && !FindFont(b.font)) return false;
  if (!IsKnownScale(b.font_scale_percent)) return false;
  if (b.zapped.size() > kMaxZapped) return false;
  for (const std::string& selector : b.zapped)
    if (!IsUsableSelector(selector)) return false;
  if (b.css.size() > kMaxCodeBytes || b.js.size() > kMaxCodeBytes || !IsValidUtf8(b.css) || !IsValidUtf8(b.js)) return false;
  return true;
}

// What a Boost holds that can be large: its CSS, its script and its zapped selectors, in bytes.
inline size_t PayloadBytes(const Boost& b) {
  size_t bytes = b.css.size() + b.js.size();
  for (const std::string& selector : b.zapped) bytes += selector.size();
  return bytes;
}
inline size_t TotalPayloadBytes(const std::vector<Boost>& list) {
  size_t bytes = 0;
  for (const Boost& b : list) bytes += PayloadBytes(b);
  return bytes;
}
// Do all the Boosts together stay inside the budget?
inline bool FitsBudget(const std::vector<Boost>& list) { return TotalPayloadBytes(list) <= kMaxTotalPayloadBytes; }
// The words the editor says when a change is not saved for that reason.
inline constexpr char kBudgetMessage[] = "Not saved: this Profile's Boosts can hold 1 MiB of code and zapped elements in all.";

// A Boost made as it was read from a preference that someone, or an older build, may have edited: whatever is wrong is put right where that is unambiguous (a name is
// cleaned or becomes "My Boost", a colour is clamped, an unknown font, size or case goes back to the default, a bad or surplus zapped selector is dropped, code that is too long
// is dropped) and false is returned where it cannot be (no usable id or host), so that record is left out.
inline bool Sanitize(Boost* b) {
  b->id = [&] { std::string id = b->id; for (char& c : id) if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a'); return id; }();
  if (!IsValidId(b->id) || !IsValidHost(b->host)) return false;
  b->name = NameFrom(b->name);
  if (b->created_ms < 0) b->created_ms = 0;
  if (!std::isfinite(b->hue)) b->hue = kDefaultHue;
  if (!std::isfinite(b->saturation)) b->saturation = kDefaultSaturation;
  b->hue = std::clamp(b->hue, 0.0, 360.0);
  b->saturation = std::clamp(b->saturation, 0.0, 1.0);
  if (!b->font.empty() && !FindFont(b->font)) b->font.clear();
  if (!IsKnownScale(b->font_scale_percent)) b->font_scale_percent = kDefaultScalePercent;
  std::vector<std::string> kept;
  for (std::string& selector : b->zapped) {
    if (kept.size() >= kMaxZapped) break;
    if (IsUsableSelector(selector) && std::find(kept.begin(), kept.end(), selector) == kept.end()) kept.push_back(std::move(selector));
  }
  b->zapped = std::move(kept);
  if (b->css.size() > kMaxCodeBytes || !IsValidUtf8(b->css)) b->css.clear();
  if (b->js.size() > kMaxCodeBytes || !IsValidUtf8(b->js)) b->js.clear();
  return true;
}

// A new Boost for `host` (a name the person has not chosen yet; everything else off).
inline Boost NewBoost(std::string id, std::string host, int64_t now_ms) {
  Boost b;
  b.id = std::move(id);
  b.host = std::move(host);
  b.created_ms = now_ms < 0 ? 0 : now_ms;
  return b;
}

// Back to the defaults (the editor's Reset): the colour, font, size, case, zapped elements and code go; the id, name, site and on or off stay.
inline void ResetLook(Boost* b) {
  b->color_mode = ColorMode::kOff;
  b->hue = kDefaultHue;
  b->saturation = kDefaultSaturation;
  b->font.clear();
  b->font_scale_percent = kDefaultScalePercent;
  b->text_case = TextCase::kNone;
  b->zapped.clear();
  b->css.clear();
  b->js.clear();
}

// Does it change nothing at all? (Used to say so in the list; a Boost may still be on.)
inline bool ChangesNothing(const Boost& b) {
  return b.color_mode == ColorMode::kOff && b.font.empty() && b.font_scale_percent == kDefaultScalePercent && b.text_case == TextCase::kNone && b.zapped.empty() && b.css.empty() &&
         b.js.empty();
}

// ---- The list ----------------------------------------------------------------------------------------------------------------------------------------------------------

inline Boost* FindBoost(std::vector<Boost>& list, std::string_view id) {
  for (Boost& b : list)
    if (b.id == id) return &b;
  return nullptr;
}
inline const Boost* FindBoost(const std::vector<Boost>& list, std::string_view id) {
  for (const Boost& b : list)
    if (b.id == id) return &b;
  return nullptr;
}

enum class AddResult { kAdded, kFull, kInvalid, kDuplicate };
inline AddResult AddBoost(std::vector<Boost>* list, Boost b) {
  if (!IsValid(b)) return AddResult::kInvalid;
  if (FindBoost(*list, b.id)) return AddResult::kDuplicate;
  if (list->size() >= kMaxBoosts) return AddResult::kFull;
  list->push_back(std::move(b));
  return AddResult::kAdded;
}
inline bool RemoveBoost(std::vector<Boost>* list, std::string_view id) {
  const auto it = std::remove_if(list->begin(), list->end(), [&](const Boost& b) { return b.id == id; });
  if (it == list->end()) return false;
  list->erase(it, list->end());
  return true;
}

// The Boosts a page of `host` gets: those that are on, for exactly that host, oldest first (so a later one wins where two disagree).
inline std::vector<const Boost*> ActiveFor(const std::vector<Boost>& list, std::string_view host) {
  std::vector<const Boost*> found;
  if (!IsValidHost(host)) return found;
  for (const Boost& b : list)
    if (b.enabled && b.host == host) found.push_back(&b);
  std::stable_sort(found.begin(), found.end(), [](const Boost* a, const Boost* b) { return a->created_ms < b->created_ms; });
  return found;
}

inline char LowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// The search box: every word the person typed is in the name or the host (letters of the ASCII alphabet match in either case).
inline bool MatchesSearch(const Boost& b, std::string_view query) {
  std::string hay = b.name + "\n" + b.host;
  for (char& c : hay) c = LowerAscii(c);
  size_t i = 0;
  while (i < query.size()) {
    while (i < query.size() && (query[i] == ' ' || query[i] == '\t')) ++i;
    size_t end = i;
    while (end < query.size() && query[end] != ' ' && query[end] != '\t') ++end;
    if (end > i) {
      std::string word(query.substr(i, end - i));
      for (char& c : word) c = LowerAscii(c);
      if (hay.find(word) == std::string::npos) return false;
    }
    i = end;
  }
  return true;
}

// The zapped list's edits: a selector joins at the end unless it is not usable, is there already or the list is full; Undo takes the newest off.
inline bool AddZapped(Boost* b, std::string_view selector) {
  if (b->zapped.size() >= kMaxZapped || !IsUsableSelector(selector)) return false;
  if (std::find(b->zapped.begin(), b->zapped.end(), selector) != b->zapped.end()) return false;
  b->zapped.emplace_back(selector);
  return true;
}
inline bool UndoZapped(Boost* b) {
  if (b->zapped.empty()) return false;
  b->zapped.pop_back();
  return true;
}

// ---- Text a page gets ------------------------------------------------------------------------------------------------------------------------------------------------

// `text` as a double-quoted JavaScript string literal that cannot end the script early or be read as markup (a "<", the line and paragraph separators and every control
// character are written as escapes). The input must be valid UTF-8 (every stored value is).
inline std::string JsLiteral(std::string_view text) {
  constexpr std::string_view kHex = "0123456789abcdef";
  std::string out = "\"";
  for (size_t i = 0; i < text.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c == '"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if (c < 0x20 || c == 0x7F || c == '<' || c == '>' || c == '&') {
      out += "\\u00";
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 15]);
    } else if (c == 0xE2 && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0x80 &&
               (static_cast<unsigned char>(text[i + 2]) == 0xA8 || static_cast<unsigned char>(text[i + 2]) == 0xA9)) {
      out += static_cast<unsigned char>(text[i + 2]) == 0xA8 ? "\\u2028" : "\\u2029";
      i += 2;
    } else {
      out.push_back(static_cast<char>(c));
    }
  }
  out += "\"";
  return out;
}

inline std::string Percent(int value) { return std::to_string(value) + "%"; }

// The stylesheet one Boost gives its site's pages (empty when it changes nothing in a page's style). The colour comes first, then the font, the size, the case, the zapped
// elements (one rule each, so one the page cannot parse does not take the others with it) and last the person's own CSS, which therefore wins.
//   * Tint: a full-page layer over the page that multiplies (a light wash of the colour, strongest on a white page) with a faint wash of the colour under it; neither takes a
//     click. The saturation is how far the colour goes: none means no layer.
//   * Invert (dark): the page is inverted and turned half way round the colour wheel (so colours stay near their own), and pictures, video and canvases are turned back.
//   * Font: every element but code, icon fonts, symbols and the like, so icons that are letters of a font stay icons.
//   * Size: the page zoom (CSS `zoom`), which also scales sites whose sizes are in pixels.
inline std::string BuildStylesheet(const Boost& b) {
  std::string css;
  if (b.color_mode == ColorMode::kTint) {
    const int hue = static_cast<int>(std::lround(std::clamp(b.hue, 0.0, 360.0))) % 360;
    const int sat = static_cast<int>(std::lround(std::clamp(b.saturation, 0.0, 1.0) * 100));
    if (sat > 0) {
      const std::string h = std::to_string(hue);
      const std::string common = "content:\"\" !important;position:fixed !important;top:0 !important;left:0 !important;right:0 !important;bottom:0 !important;"
                                 "z-index:2147483647 !important;pointer-events:none !important;";
      css += "html::before{" + common + "background:hsl(" + h + " " + Percent(sat) + " 50% / " + Percent(8 + sat * 14 / 100) + ") !important}\n";
      css += "html::after{" + common + "mix-blend-mode:multiply !important;background:hsl(" + h + " " + Percent(sat) + " " + Percent(100 - sat * 40 / 100) + ") !important}\n";
    }
  } else if (b.color_mode == ColorMode::kInvert) {
    css += "html{filter:invert(1) hue-rotate(180deg) !important;background-color:#fff !important}\n";
    css += "img,picture,video,canvas,svg image,[style*=\"background-image\"]{filter:invert(1) hue-rotate(180deg) !important}\n";
  }
  if (const Font* font = FindFont(b.font)) {
    css += std::string("html,body,body :where(:not(code,pre,kbd,samp,tt,i,svg,svg *,[class*=\"icon\" i],[class*=\"material\" i],[class*=\"glyph\" i],[class*=\"emoji\" i],"
                       "[class^=\"fa\" i],[class*=\" fa-\" i])){font-family:") + font->stack + " !important}\n";
  }
  if (b.font_scale_percent != kDefaultScalePercent && IsKnownScale(b.font_scale_percent)) css += "html{zoom:" + Percent(b.font_scale_percent) + " !important}\n";
  if (b.text_case == TextCase::kUpper) css += "body,body *{text-transform:uppercase !important}\n";
  else if (b.text_case == TextCase::kLower) css += "body,body *{text-transform:lowercase !important}\n";
  for (const std::string& selector : b.zapped)
    if (IsUsableSelector(selector)) css += selector + "{display:none !important}\n";
  if (!b.css.empty()) css += b.css + "\n";
  return css;
}

// What a page gets when several Boosts are on for its host: their stylesheets in order.
inline std::string BuildStylesheetFor(const std::vector<const Boost*>& boosts) {
  std::string css;
  for (const Boost* b : boosts) css += BuildStylesheet(*b);
  return css;
}

// ---- Scripts the browser injects (into one isolated world; nothing here is visible to the page's own scripts) --------------------------------------------------

// Known limitation: a constructed stylesheet is reachable from the page's own scripts through the CSSOM (document.adoptedStyleSheets), so a page can read a Boost's CSS and
// zapped selectors, and can remove the sheet. Chromium has no browser-side way to add a user-origin sheet to an ordinary page except the extensions' renderer path
// (extensions::mojom::LocalFrame, which needs an extension host), so this is what is used; a page that wants to undo a Boost can, and nothing the page does reaches the
// preference. The sheet is not a <style> element, which a Content-Security-Policy could refuse.
//
// Puts the stylesheet on the page (replacing the one it put earlier) and takes the zap picker's own preview rules off, since the sheet now has them. A constructed
// stylesheet, not a <style> element, so a page's Content-Security-Policy cannot refuse it; the element is the fallback where constructed sheets do not exist. It does
// nothing on a page whose host is not `host`.
inline std::string ApplyScript(std::string_view host, std::string_view css) {
  return std::string("(function(host,css){try{if(location.hostname!==host)return;var d=document,g=globalThis;"
                     "if(typeof CSSStyleSheet==='function'&&'adoptedStyleSheets' in d){var s=g.__crescentBoostSheet;if(!s){s=new CSSStyleSheet();g.__crescentBoostSheet=s;}"
                     "s.replaceSync(css);if(d.adoptedStyleSheets.indexOf(s)<0)d.adoptedStyleSheets=d.adoptedStyleSheets.concat([s]);}"
                     "else{var e=d.getElementById('crescent-boost-style');if(!e){e=d.createElement('style');e.id='crescent-boost-style';(d.head||d.documentElement).appendChild(e);}e.textContent=css;}"
                     "var z=g.__crescentZap;if(z&&z.sheet){z.sheet.replaceSync('');}}catch(x){}})(") +
         JsLiteral(host) + "," + JsLiteral(css) + ")";
}

// Takes the Boost's stylesheet off the page (a Boost turned off, or deleted, or one that no longer has anything to say).
inline std::string RemoveScript(std::string_view host) {
  return std::string("(function(host){try{if(location.hostname!==host)return;var d=document,g=globalThis,s=g.__crescentBoostSheet;"
                     "if(s){s.replaceSync('');d.adoptedStyleSheets=d.adoptedStyleSheets.filter(function(x){return x!==s;});g.__crescentBoostSheet=null;}"
                     "var e=d.getElementById('crescent-boost-style');if(e)e.remove();var z=g.__crescentZap;if(z&&z.sheet)z.sheet.replaceSync('');}catch(x){}})(") +
         JsLiteral(host) + ")";
}

// The person's own script, once for a load of the page, in the same isolated world: the page's document and DOM, not its variables. It does nothing on a page whose host
// is not `host`, and an error in it is caught.
inline std::string UserScript(std::string_view host, std::string_view js) {
  return std::string("(function(){if(location.hostname!==") + JsLiteral(host) + ")return;try{\n" + std::string(js) + "\n}catch(error){}})()";
}

// The zap picker (Zap in the editor). Start turns it on in the page: the element under the pointer gets an outline, a click hides it (at once, by a rule of its own that the
// next ApplyScript replaces with the Boost's) and queues the element's selector, and Esc ends it. Poll answers {"active":bool,"picked":[selectors]} and empties the queue;
// Stop ends it. A selector is an id if that is unique, then tag and classes if that is unique, then an nth-of-type path up from the element until it is unique, never longer
// than kMaxSelectorChars (a longer one is not queued). The picker never acts on a page whose host is not `host`.
inline std::string ZapStartScript(std::string_view host) {
  return std::string(R"JS((function(host){
if(location.hostname!==host)return 'other';
var g=globalThis,d=document;
if(g.__crescentZap&&g.__crescentZap.active)return 'active';
if(g.__crescentZap&&g.__crescentZap.stop)g.__crescentZap.stop(true);
var z=g.__crescentZap={active:true,queue:[],sheet:null,hover:null,saved:null};
try{z.sheet=new CSSStyleSheet();d.adoptedStyleSheets=d.adoptedStyleSheets.concat([z.sheet]);}catch(e){z.sheet=null;}
var LIMIT=)JS") + std::to_string(kMaxSelectorChars) + R"JS(,QUEUE=)JS" + std::to_string(kMaxPickQueue) + R"JS(;
function esc(s){return (g.CSS&&g.CSS.escape)?g.CSS.escape(s):String(s).replace(/[^a-zA-Z0-9_-]/g,'\\$&');}
function unique(sel){try{return d.querySelectorAll(sel).length===1;}catch(e){return false;}}
function selectorFor(el){
  var s;
  if(el.id){s='#'+esc(el.id);if(unique(s))return s;}
  var tag=el.localName,classes=[].slice.call(el.classList,0,3).map(esc);
  if(classes.length){s=tag+'.'+classes.join('.');if(unique(s))return s;}
  var parts=[],node=el;
  while(node&&node.nodeType===1&&node!==d.documentElement){
    var name=node.localName,parent=node.parentElement;
    if(node.id&&node!==el){var anchor='#'+esc(node.id);if(unique(anchor)){parts.unshift(anchor);break;}}
    if(parent){var same=[].filter.call(parent.children,function(c){return c.localName===name;});if(same.length>1)name+=':nth-of-type('+(same.indexOf(node)+1)+')';}
    parts.unshift(name);node=parent;
    s=parts.join('>');
    if(unique(s))break;
  }
  s=parts.join('>');
  return unique(s)?s:null;
}
function restore(){if(z.hover&&z.saved){z.hover.style.outline=z.saved.o;z.hover.style.outlineOffset=z.saved.f;}z.hover=null;z.saved=null;}
function inert(e){if(e.isTrusted!==true)return;e.preventDefault();e.stopPropagation();e.stopImmediatePropagation();}
function move(e){if(e.isTrusted!==true)return;var t=e.target;if(!t||t.nodeType!==1||t===d.documentElement||t===d.body){restore();return;}
  if(t===z.hover)return;restore();z.hover=t;z.saved={o:t.style.outline,f:t.style.outlineOffset};t.style.outline='2px solid #7c5cff';t.style.outlineOffset='-2px';}
function click(e){if(e.isTrusted!==true)return;inert(e);var t=e.target;if(!t||t.nodeType!==1||t===d.documentElement||t===d.body)return;
  restore();var s=selectorFor(t);
  if(s&&s.length<=LIMIT&&z.queue.length<QUEUE){z.queue.push(s);if(z.sheet){try{z.sheet.insertRule(s+'{display:none !important}',z.sheet.cssRules.length);}catch(x){}}}}
function key(e){if(e.isTrusted===true&&e.key==='Escape'){inert(e);stop();}}
function stop(clear){
  if(z.active){z.active=false;restore();
    Object.keys(z.handlers).forEach(function(n){g.removeEventListener(n,z.handlers[n],true);});}
  // The preview rules go too when asked (the editor closing, Reset, the page leaving): until the next apply they are all that hides what was picked.
  if(clear&&z.sheet){try{z.sheet.replaceSync('');d.adoptedStyleSheets=d.adoptedStyleSheets.filter(function(x){return x!==z.sheet;});}catch(e){}z.sheet=null;}}
z.handlers={mousemove:move,click:click,mousedown:inert,mouseup:inert,pointerdown:inert,pointerup:inert,auxclick:inert,contextmenu:inert,keydown:key,pagehide:function(){stop(true);}};
z.stop=stop;
Object.keys(z.handlers).forEach(function(n){g.addEventListener(n,z.handlers[n],true);});
return 'started';
}))JS" + "(" + JsLiteral(host) + ")";
}
inline std::string ZapPollScript(std::string_view host) {
  return std::string("(function(host){var none=JSON.stringify({active:false,picked:[]});if(location.hostname!==host)return none;var z=globalThis.__crescentZap;if(!z)return none;"
                     "var p=z.queue.splice(0,") + std::to_string(kMaxPickQueue) + ");z.queue.length=0;return JSON.stringify({active:!!z.active,picked:p});})(" + JsLiteral(host) + ")";
}
inline std::string ZapStopScript(std::string_view host) {
  return std::string("(function(host){var none=JSON.stringify({active:false,picked:[]});if(location.hostname!==host)return none;var z=globalThis.__crescentZap;if(!z)return none;if(z.stop)z.stop(true);"
                     "var p=z.queue.splice(0,") + std::to_string(kMaxPickQueue) + ");z.queue.length=0;return JSON.stringify({active:false,picked:p});})(" + JsLiteral(host) + ")";
}

}  // namespace crescent::boost
