// Copyright 2026 Crescent Authors. MIT License.
// Theme variables: see theme_css.h.
#include "native/core/config/theme_css.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crescent::config {

ThemeCssLook::ThemeCssLook() = default;
ThemeCssLook::ThemeCssLook(const ThemeCssLook&) = default;
ThemeCssLook::ThemeCssLook(ThemeCssLook&&) = default;
ThemeCssLook& ThemeCssLook::operator=(const ThemeCssLook&) = default;
ThemeCssLook& ThemeCssLook::operator=(ThemeCssLook&&) = default;
ThemeCssLook::~ThemeCssLook() = default;

ThemeVariable::ThemeVariable() = default;
ThemeVariable::ThemeVariable(std::string_view variable_name, std::string variable_value) : name(variable_name), value(std::move(variable_value)) {}
ThemeVariable::ThemeVariable(const ThemeVariable&) = default;
ThemeVariable::ThemeVariable(ThemeVariable&&) = default;
ThemeVariable& ThemeVariable::operator=(const ThemeVariable&) = default;
ThemeVariable& ThemeVariable::operator=(ThemeVariable&&) = default;
ThemeVariable::~ThemeVariable() = default;

namespace {

constexpr std::string_view kHexDigits = "0123456789abcdef";
constexpr uint32_t kReplacement = 0xFFFD;

void AppendHex2(uint32_t value, std::string* out) {
  out->push_back(kHexDigits[(value >> 4) & 0xF]);
  out->push_back(kHexDigits[value & 0xF]);
}

// The code point of `text` at `at`, and how many bytes it takes: one byte of anything that is not a whole, shortest-form, valid sequence, as kReplacement.
uint32_t DecodeAt(std::string_view text, size_t at, size_t* length) {
  *length = 1;
  const unsigned char lead = static_cast<unsigned char>(text[at]);
  if (lead < 0x80) return lead;
  size_t extra = 0;
  uint32_t code = 0;
  uint32_t least = 0;
  if (lead >= 0xC2 && lead <= 0xDF) {
    extra = 1;
    code = lead & 0x1Fu;
    least = 0x80;
  } else if (lead >= 0xE0 && lead <= 0xEF) {
    extra = 2;
    code = lead & 0x0Fu;
    least = 0x800;
  } else if (lead >= 0xF0 && lead <= 0xF4) {
    extra = 3;
    code = lead & 0x07u;
    least = 0x10000;
  } else {
    return kReplacement;
  }
  if (at + extra >= text.size()) return kReplacement;
  for (size_t i = 1; i <= extra; ++i) {
    const unsigned char next = static_cast<unsigned char>(text[at + i]);
    if ((next & 0xC0) != 0x80) return kReplacement;
    code = (code << 6) | (next & 0x3Fu);
  }
  if (code < least || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return kReplacement;
  *length = extra + 1;
  return code;
}

bool IsPlainCharacter(uint32_t code) {
  return (code >= 'a' && code <= 'z') || (code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') || code == ' ' || code == '-' || code == '_' ||
         code == '.';
}

uint32_t ChannelsOf(uint32_t argb, int shift) { return (argb >> shift) & 0xFF; }

// The colour half way between `a` and `b`, in every channel, the alpha too; an exact half goes up, as MixThemeColor does.
uint32_t HalfWay(uint32_t a, uint32_t b) {
  uint32_t out = 0;
  for (int shift : {24, 16, 8, 0}) out |= ((ChannelsOf(a, shift) + ChannelsOf(b, shift) + 1) / 2) << shift;
  return out;
}

// The variable's colour, from the look's colours by token name: the last of the same name, clear when none.
uint32_t TokenColour(const ThemeCssLook& look, std::string_view token) {
  if (token == "bar_outline") return look.bar_outline;
  if (token == "bar_line_1") return look.bar_line[0];
  if (token == "bar_line_2") return look.bar_line[1];
  if (token == "bar_line_3") return look.bar_line[2];
  uint32_t colour = 0;
  for (const TokenValue& value : look.look.colors) {
    if (value.name == token) colour = value.color;
  }
  return colour;
}

}  // namespace

std::string ThemeCssColour(uint32_t argb) {
  std::string out;
  const uint32_t alpha = ChannelsOf(argb, 24);
  if (alpha == 0xFF) {
    out = "#";
    for (int shift : {16, 8, 0}) AppendHex2(ChannelsOf(argb, shift), &out);
    return out;
  }
  out = "rgba(" + std::to_string(ChannelsOf(argb, 16)) + ", " + std::to_string(ChannelsOf(argb, 8)) + ", " + std::to_string(ChannelsOf(argb, 0)) + ", ";
  // alpha / 255 to three decimals. No exact half is possible (1000 * alpha / 255 has a denominator of 51), so rounding is not a matter of taste.
  const uint32_t thousandths = (alpha * 1000 + 127) / 255;
  out += std::to_string(thousandths / 1000) + "." + std::to_string(thousandths / 100 % 10) + std::to_string(thousandths / 10 % 10) + std::to_string(thousandths % 10);
  out += ")";
  return out;
}

std::string ThemeCssSize(int pixels) { return std::to_string(std::clamp(pixels, 0, kMaxThemeCssPixels)) + "px"; }

std::string ThemeCssString(std::string_view text) {
  std::string out = "\"";
  size_t at = 0;
  size_t kept = 0;
  while (at < text.size() && kept < kMaxThemeCssStringCharacters) {
    size_t length = 0;
    uint32_t code = DecodeAt(text, at, &length);
    at += length;
    ++kept;
    if (IsPlainCharacter(code)) {
      out.push_back(static_cast<char>(code));
      continue;
    }
    // A control character is the replacement character: never the control character itself, not even escaped.
    if (code < 0x20 || code == 0x7F) code = kReplacement;
    out.push_back('\\');
    bool started = false;
    for (int shift = 20; shift >= 0; shift -= 4) {
      const uint32_t digit = (code >> shift) & 0xF;
      if (digit != 0 || started || shift == 0) {
        out.push_back(kHexDigits[digit]);
        started = true;
      }
    }
    out.push_back(' ');
  }
  out.push_back('"');
  return out;
}

std::vector<ThemeVariable> ThemeVariables(const ThemeCssLook& look) {
  std::vector<ThemeVariable> out;
  out.reserve(kThemeVariables.size());
  const uint32_t top = TokenColour(look, "sidebar_top");
  const uint32_t bottom = TokenColour(look, "sidebar_bottom");
  for (const ThemeVariableSpec& spec : kThemeVariables) {
    switch (spec.kind) {
      case ThemeVariableKind::kColour: {
        uint32_t colour = TokenColour(look, spec.source);
        // A sidebar of two colours has no middle stop; the variable is half way between them, as the templates' is.
        if (spec.source == "sidebar_middle" && ChannelsOf(colour, 24) == 0) colour = HalfWay(top, bottom);
        out.emplace_back(spec.name, ThemeCssColour(colour));
        break;
      }
      case ThemeVariableKind::kSize: {
        int pixels = look.panel_radius;
        if (spec.source == "content_radius") pixels = look.content_radius;
        if (spec.source == "content_inset") pixels = look.content_inset;
        out.emplace_back(spec.name, ThemeCssSize(pixels));
        break;
      }
      case ThemeVariableKind::kKeyword:
        out.emplace_back(spec.name, look.look.light ? "light" : "dark");
        break;
      case ThemeVariableKind::kString:
        out.emplace_back(spec.name, ThemeCssString(look.theme));
        break;
    }
  }
  return out;
}

std::string ThemeVariablesCss(const ThemeCssLook& look) {
  std::string out = ":root {\n";
  for (const ThemeVariable& variable : ThemeVariables(look)) {
    out += "  ";
    out += variable.name;
    out += ": ";
    out += variable.value;
    out += ";\n";
  }
  out += "}\n";
  return out;
}

}  // namespace crescent::config
