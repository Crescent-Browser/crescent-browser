// Copyright 2026 Crescent Authors. MIT License.
// The names of the devices on the Hub computer's device list (Settings > Account, phone sync): pure rules, checked by phone_sync_smoke.
//
// A device calls itself something (a phone sends its model or the name its person gave it: "iPhone 12 Pro Max", "Ana's iPhone"; a computer is named by what the Hub knew of it). What the list
// shows is that name as plain text, cut to a length, and, when two devices call themselves the same, told apart by a number ("iPhone", "iPhone (2)"), never by a piece of an id.
#ifndef CRESCENT_DEVICE_NAMES_POLICY_H_
#define CRESCENT_DEVICE_NAMES_POLICY_H_

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/strings/string_number_conversions.h"

namespace crescent::phone_sync {

// A device name is cut to this many characters (not bytes: "Ana’s iPhone" in another script is not cut in the middle of a letter).
inline constexpr size_t kMaxDeviceNameChars = 64;

namespace device_names_internal {

// One UTF-8 sequence at `i`: its length and code point, or 0 for bytes that are not valid UTF-8 (overlong, surrogate, past U+10FFFF, cut short).
inline size_t ReadUtf8(std::string_view text, size_t i, uint32_t* code_point) {
  const unsigned char first = static_cast<unsigned char>(text[i]);
  size_t length = 0;
  uint32_t value = 0;
  if (first < 0x80) {
    *code_point = first;
    return 1;
  } else if (first >= 0xC2 && first <= 0xDF) {
    length = 2;
    value = first & 0x1F;
  } else if (first >= 0xE0 && first <= 0xEF) {
    length = 3;
    value = first & 0x0F;
  } else if (first >= 0xF0 && first <= 0xF4) {
    length = 4;
    value = first & 0x07;
  } else {
    return 0;
  }
  if (i + length > text.size()) return 0;
  for (size_t k = 1; k < length; ++k) {
    const unsigned char next = static_cast<unsigned char>(text[i + k]);
    if ((next & 0xC0) != 0x80) return 0;
    value = (value << 6) | (next & 0x3F);
  }
  if ((length == 3 && value < 0x800) || (length == 4 && (value < 0x10000 || value > 0x10FFFF)) || (value >= 0xD800 && value <= 0xDFFF)) return 0;
  *code_point = value;
  return length;
}

// "iPhone" for 1 (or less), "iPhone (2)" for 2.
inline std::string NumberedText(const std::string& name, int number) {
  return number > 1 ? name + " (" + base::NumberToString(number) + ")" : name;
}

// Characters that show nothing or change how the text around them is drawn: controls, zero-width and direction marks, the Arabic letter mark, tag characters and the Hangul fillers (which draw
// as blanks). A name made of them could hide or reorder what it says. The joiners U+200C and U+200D are NOT here: they belong inside some names (see IsJoiner).
inline bool IsHidden(uint32_t c) {
  return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0xAD || c == 0x061C || c == 0x115F || c == 0x1160 || c == 0x200B || c == 0x200E || c == 0x200F || (c >= 0x202A && c <= 0x202E) ||
         (c >= 0x2060 && c <= 0x2064) || (c >= 0x2066 && c <= 0x206F) || c == 0x3164 || c == 0xFEFF || c == 0xFFA0 || (c >= 0xFFF9 && c <= 0xFFFC) || c == 0xFFFE || c == 0xFFFF ||
         (c >= 0xE0000 && c <= 0xE007F);
}

// Zero-width non-joiner and joiner: kept between two characters ("می‌خواهم", emoji families), dropped where they have nothing to join (the ends, next to a space, doubled).
inline bool IsJoiner(uint32_t c) { return c == 0x200C || c == 0x200D; }

// Tabs, line breaks and the other blanks: each is a space (runs of them are made one).
inline bool IsSpaceLike(uint32_t c) {
  return c == ' ' || c == 0xA0 || (c >= 0x09 && c <= 0x0D) || c == 0x85 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

// A character that goes on the one before it (a combining mark, a variation selector, a skin tone, a joiner, a Hangul vowel or final): a name is not cut in front of one. A simple list of the
// common ranges, not the whole of Unicode's grapheme rules.
inline bool IsExtender(uint32_t c) {
  return (c >= 0x0300 && c <= 0x036F) || (c >= 0x0483 && c <= 0x0489) || (c >= 0x0591 && c <= 0x05BD) || c == 0x05BF || c == 0x05C1 || c == 0x05C2 || c == 0x05C4 || c == 0x05C5 || c == 0x05C7 ||
         (c >= 0x0610 && c <= 0x061A) || (c >= 0x064B && c <= 0x065F) || c == 0x0670 || (c >= 0x06D6 && c <= 0x06DC) || (c >= 0x06DF && c <= 0x06E4) || (c >= 0x0900 && c <= 0x0903) ||
         (c >= 0x093A && c <= 0x094F) || (c >= 0x0951 && c <= 0x0957) || (c >= 0x0E31 && c <= 0x0E3A && c != 0x0E32 && c != 0x0E33) || (c >= 0x0E47 && c <= 0x0E4E) || (c >= 0x1160 && c <= 0x11FF) ||
         (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x1DC0 && c <= 0x1DFF) || IsJoiner(c) || (c >= 0x20D0 && c <= 0x20FF) || (c >= 0x302A && c <= 0x302F) || c == 0x3099 || c == 0x309A ||
         (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xFE20 && c <= 0xFE2F) || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0100 && c <= 0xE01EF);
}
inline bool IsRegionalIndicator(uint32_t c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }

inline std::string LowerAscii(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

// One kept character: its code point and its bytes (a view into the text, or into a literal for a space).
struct Piece {
  uint32_t code_point = 0;
  std::string_view bytes;
};

// May the name be cut in front of piece `cut` (0 < cut < size)? Not in front of a character that goes on the one before it, not right after a joiner (the next character is the rest of the
// sequence), and not between the two halves of a flag (a pair of regional indicators).
inline bool IsSafeCut(const std::vector<Piece>& pieces, size_t cut) {
  if (IsExtender(pieces[cut].code_point) || IsJoiner(pieces[cut - 1].code_point)) return false;
  if (IsRegionalIndicator(pieces[cut].code_point)) {
    size_t run = 0;
    while (run < cut && IsRegionalIndicator(pieces[cut - 1 - run].code_point)) ++run;
    if (run % 2 == 1) return false;
  }
  return true;
}

inline void TrimEnd(std::vector<Piece>* pieces) {
  while (!pieces->empty() && (pieces->back().code_point == ' ' || IsJoiner(pieces->back().code_point))) pieces->pop_back();
}

}  // namespace device_names_internal

// Plain text for a list: bytes that are not UTF-8 and hidden characters dropped, tabs and line breaks made spaces, runs of spaces made one, the ends trimmed, cut to kMaxDeviceNameChars characters
// (code points) backing off to a safe place: never between a letter and its accent, inside an emoji sequence joined by U+200D, or inside a flag. "" when nothing is left.
inline std::string SanitizeDeviceName(std::string_view text) {
  using device_names_internal::Piece;
  std::vector<Piece> pieces;
  bool pending_space = false;
  for (size_t i = 0; i < text.size();) {
    uint32_t c = 0;
    const size_t length = device_names_internal::ReadUtf8(text, i, &c);
    if (length == 0) {
      ++i;
      continue;
    }
    const std::string_view one = text.substr(i, length);
    i += length;
    if (device_names_internal::IsSpaceLike(c)) {
      device_names_internal::TrimEnd(&pieces);  // (a joiner right before a space has nothing to join)
      pending_space = !pieces.empty();
      continue;
    }
    if (device_names_internal::IsHidden(c)) continue;
    if (device_names_internal::IsJoiner(c) && (pending_space || pieces.empty() || device_names_internal::IsJoiner(pieces.back().code_point))) continue;
    if (pending_space) {
      pieces.push_back({' ', " "});
      pending_space = false;
    }
    pieces.push_back({c, one});
  }
  device_names_internal::TrimEnd(&pieces);
  if (pieces.size() > kMaxDeviceNameChars) {
    size_t cut = kMaxDeviceNameChars;
    while (cut > 0 && !device_names_internal::IsSafeCut(pieces, cut)) --cut;
    if (cut == 0) cut = kMaxDeviceNameChars;  // one unbroken run longer than the limit: cut it where the limit is
    pieces.erase(pieces.begin() + static_cast<std::ptrdiff_t>(cut), pieces.end());
    device_names_internal::TrimEnd(&pieces);
  }
  std::string out;
  for (const device_names_internal::Piece& piece : pieces) out.append(piece.bytes);
  return out;
}

// What the list says of two devices that call themselves the same: the first to join keeps the name, the next ones are "(2)", "(3)". The order is the order they joined this Hub (`joined`, a
// sequence number kept in devices.json when a device is added; 0 for a device kept before that, which comes first, by id), so the number of a device does not change when another one joins, and
// an old phone never becomes "(2)" because a new phone's id sorts before it. Names are compared without regard to case. A device with no name has no number. A number is never given twice:
// a device that is called "iPhone (2)" itself keeps that name and the next "iPhone" is "iPhone (3)", so two titles are never the same.
struct NamedDevice {
  std::string id;
  std::string name;
  int joined = 0;
};
inline std::vector<int> DeviceNumbers(const std::vector<NamedDevice>& devices) {
  std::vector<size_t> order(devices.size());
  for (size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::stable_sort(order.begin(), order.end(), [&devices](size_t a, size_t b) {
    if (devices[a].joined != devices[b].joined) return devices[a].joined < devices[b].joined;
    return devices[a].id < devices[b].id;
  });
  std::vector<int> numbers(devices.size(), 1);
  std::set<std::string> shown;  // what the list says so far, lower case
  for (size_t index : order) {
    if (devices[index].name.empty()) continue;
    int number = 1;
    while (shown.contains(device_names_internal::LowerAscii(device_names_internal::NumberedText(devices[index].name, number)))) ++number;
    numbers[index] = number;
    shown.insert(device_names_internal::LowerAscii(device_names_internal::NumberedText(devices[index].name, number)));
  }
  return numbers;
}
inline std::string NumberedName(const std::string& name, int number) {
  return device_names_internal::NumberedText(name, number);
}

// The name a computer that was the Hub keeps on the new Hub's list after a move: what the Hub said it was called, else the name this Hub already had for it, else "Mac"
// ("Computer" when it was a PC: `platform` is that computer's). Never an id.
inline std::string FormerHubName(std::string_view reported, std::string_view known, std::string_view platform = "macos") {
  std::string name = SanitizeDeviceName(reported);
  if (name.empty()) name = SanitizeDeviceName(known);
  return !name.empty() ? name : std::string(platform == "windows" ? "Computer" : "Mac");
}

// Whether a platform's own word already says what the name says, so the list does not add it ("iPhone 12 Pro Max · iPhone or iPad"). Only a phone or tablet named after itself.
inline bool NameSaysPlatform(std::string_view platform, std::string_view name) {
  if (platform != "ios") return false;
  const std::string lower = device_names_internal::LowerAscii(name);
  return lower.find("iphone") != std::string::npos || lower.find("ipad") != std::string::npos;
}

}  // namespace crescent::phone_sync

#endif  // CRESCENT_DEVICE_NAMES_POLICY_H_
