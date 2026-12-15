// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <array>
#include <cstdint>
#include <string_view>
#include <vector>
#include "crescent/workspace_registry.h"
namespace crescent {
inline constexpr char kProfileEmojiPref[] = "crescent.profile_emoji";
inline constexpr std::array<std::u16string_view, 30> kSpaceIcons = {
 u"",u"💼",u"🏠",u"💰",u"🌎",u"🎨",u"🚀",u"🌙",u"⭐",u"🌱",
 u"🎮",u"🎵",u"📚",u"🧪",u"💻",u"☕",u"✈️",u"🏖️",u"🍀",u"🐱",
 u"🐶",u"🦊",u"🐼",u"🔥",u"💎",u"🌈",u"🛠️",u"📷",u"🎬",u"🎯"};
// Exactly one emoji sequence (as imported from Arc or Zen): one or more
// elements joined by ZWJ. An element is a keycap (digit, # or *, optional
// FE0F, then 20E3), a flag (two regional indicators), or an emoji followed by
// optional variation selectors, one skin tone and a tag sequence ending in
// the cancel tag. No text, no second emoji without a joiner; at most 16
// UTF-16 units.
inline bool IsEmojiIcon(std::u16string_view icon) {
 if (icon.empty() || icon.size() > 16) return false;
 std::vector<uint32_t> points;
 for (size_t i = 0; i < icon.size(); ++i) {
  uint32_t c = icon[i];
  if (c >= 0xD800 && c <= 0xDBFF) {
   if (i + 1 >= icon.size() || icon[i + 1] < 0xDC00 || icon[i + 1] > 0xDFFF) return false;
   c = 0x10000 + ((c - 0xD800) << 10) + (icon[i + 1] - 0xDC00);
   ++i;
  } else if (c >= 0xDC00 && c <= 0xDFFF) {
   return false;
  }
  points.push_back(c);
 }
 auto regional = [](uint32_t c) { return c >= 0x1F1E6 && c <= 0x1F1FF; };
 auto skin = [](uint32_t c) { return c >= 0x1F3FB && c <= 0x1F3FF; };
 auto selector = [](uint32_t c) { return c == 0xFE0F || c == 0xFE0E; };
 auto tag = [](uint32_t c) { return c >= 0xE0020 && c <= 0xE007E; };
 auto emoji = [&](uint32_t c) {
  if (regional(c) || skin(c)) return false;
  return (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x2600 && c <= 0x27BF) ||
         (c >= 0x2300 && c <= 0x23FF) || (c >= 0x2B00 && c <= 0x2BFF) ||
         (c >= 0x2190 && c <= 0x21FF) || (c >= 0x3030 && c <= 0x303D) ||
         c == 0x00A9 || c == 0x00AE || c == 0x203C || c == 0x2049 ||
         c == 0x2122 || c == 0x2139 || c == 0x3297 || c == 0x3299;
 };
 size_t i = 0;
 const size_t n = points.size();
 auto at = [&](size_t k) { return k < n ? points[k] : 0u; };
 while (true) {
  const uint32_t c = at(i);
  if ((c >= '0' && c <= '9') || c == '#' || c == '*') {
   ++i;
   if (selector(at(i))) ++i;
   if (at(i) != 0x20E3) return false;
   ++i;
  } else if (regional(c)) {
   if (!regional(at(i + 1))) return false;
   i += 2;
  } else if (emoji(c)) {
   ++i;
   if (selector(at(i))) ++i;
   if (skin(at(i))) ++i;
   if (selector(at(i))) ++i;
   if (tag(at(i))) {
    while (tag(at(i))) ++i;
    if (at(i) != 0xE007F) return false;
    ++i;
   }
  } else {
   return false;
  }
  if (i == n) return true;
  if (at(i) != 0x200D || i + 1 == n) return false;
  ++i;
 }
}
inline bool IsSpaceIcon(std::u16string_view icon) {
 for (auto candidate : kSpaceIcons) if (candidate == icon) return true;
 return IsEmojiIcon(icon);
}
inline std::u16string SpaceIcon(const base::DictValue& record) {
 const auto* value = record.FindString("icon");
 if (!value || !base::IsStringUTF8(*value)) return {};
 const auto icon = base::UTF8ToUTF16(*value);
 return IsSpaceIcon(icon) ? icon : std::u16string();
}
inline bool SetSpaceIcon(base::DictValue& data, std::string_view id, std::u16string_view icon) {
 if (!IsSpaceIcon(icon) || !HasSpaceID(data,id)) return false;
 for (auto& value : *data.FindList("spaces")) {
  auto& record = value.GetDict();
  if (*record.FindString("id") == id) { const std::string* was = record.FindString("icon"); if ((was ? *was : std::string()) != base::UTF16ToUTF8(icon)) record.Remove(kSpaceStandInKey); record.Set("icon",base::UTF16ToUTF8(icon)); return true; }
 }
 return false;
}
}
