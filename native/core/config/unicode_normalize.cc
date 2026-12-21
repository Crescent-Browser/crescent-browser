// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/unicode_normalize.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "native/core/config/case_fold.h"
#include "native/core/config/default_ignorable_table.h"
#include "native/core/config/internal.h"
#include "native/core/config/normalization_table.h"

namespace crescent::config {
namespace {

// Hangul syllables are composed and decomposed by arithmetic (Unicode chapter 3.12), not by the tables.
constexpr uint32_t kSBase = 0xAC00, kLBase = 0x1100, kVBase = 0x1161, kTBase = 0x11A7;
constexpr uint32_t kLCount = 19, kVCount = 21, kTCount = 28;
constexpr uint32_t kNCount = kVCount * kTCount;
constexpr uint32_t kSCount = kLCount * kNCount;

// ASCII is in both forms already, and most names are ASCII, so they skip the tables.
bool IsAscii(std::string_view text) {
  return std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

// The code points of valid UTF-8 text.
std::optional<std::u32string> Decode(std::string_view text) {
  if (!internal::ValidUtf8(text)) return std::nullopt;
  std::u32string out;
  out.reserve(text.size());
  for (size_t pos = 0; pos < text.size();) {
    const auto byte = [&](size_t i) { return static_cast<uint32_t>(static_cast<unsigned char>(text[pos + i])); };
    const uint32_t lead = byte(0);
    const size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    uint32_t code = length == 1 ? lead : lead & (0x7Fu >> length);
    for (size_t i = 1; i < length; ++i) code = (code << 6) | (byte(i) & 0x3F);
    out.push_back(static_cast<char32_t>(code));
    pos += length;
  }
  return out;
}

std::string Encode(const std::u32string& codes) {
  std::string out;
  out.reserve(codes.size());
  for (const char32_t code : codes) internal::AppendUtf8(&out, static_cast<uint32_t>(code));
  return out;
}

void Decompose(uint32_t code, std::u32string& out) {
  if (code >= kSBase && code < kSBase + kSCount) {
    const uint32_t index = code - kSBase;
    out.push_back(static_cast<char32_t>(kLBase + index / kNCount));
    out.push_back(static_cast<char32_t>(kVBase + (index % kNCount) / kTCount));
    if (index % kTCount != 0) out.push_back(static_cast<char32_t>(kTBase + index % kTCount));
    return;
  }
  const auto row = std::lower_bound(internal::kDecompositions.begin(), internal::kDecompositions.end(), code,
                                    [](const internal::Decomposition& d, uint32_t c) { return d.code < c; });
  if (row == internal::kDecompositions.end() || row->code != code) {
    out.push_back(static_cast<char32_t>(code));
    return;
  }
  Decompose(row->first, out);
  if (row->second != 0) Decompose(row->second, out);
}

// Full canonical decomposition, then each run of combining marks sorted by class, marks of one class staying in their order.
std::u32string Decomposed(const std::u32string& codes) {
  std::u32string out;
  out.reserve(codes.size());
  for (const char32_t code : codes) Decompose(static_cast<uint32_t>(code), out);
  const auto starts = [](char32_t c) { return CanonicalCombiningClass(static_cast<uint32_t>(c)) == 0; };
  for (auto begin = out.begin(); begin != out.end();) {
    if (starts(*begin)) {
      ++begin;
      continue;
    }
    const auto end = std::find_if(begin, out.end(), starts);
    std::stable_sort(begin, end, [](char32_t a, char32_t b) { return CanonicalCombiningClass(static_cast<uint32_t>(a)) < CanonicalCombiningClass(static_cast<uint32_t>(b)); });
    begin = end;
  }
  return out;
}

// What `first` and `second` compose to, or 0.
uint32_t Compose(uint32_t first, uint32_t second) {
  if (first >= kLBase && first < kLBase + kLCount && second >= kVBase && second < kVBase + kVCount) {
    return kSBase + ((first - kLBase) * kVCount + (second - kVBase)) * kTCount;
  }
  if (first >= kSBase && first < kSBase + kSCount && (first - kSBase) % kTCount == 0 && second > kTBase && second < kTBase + kTCount) {
    return first + (second - kTBase);
  }
  const std::pair<uint32_t, uint32_t> want(first, second);
  const auto row = std::lower_bound(internal::kCompositions.begin(), internal::kCompositions.end(), want,
                                    [](const internal::Composition& c, const std::pair<uint32_t, uint32_t>& w) { return std::make_pair(c.first, c.second) < w; });
  return row != internal::kCompositions.end() && row->first == first && row->second == second ? row->composed : 0;
}

// The canonical composition of decomposed, ordered text: each mark joins the last starter before it unless a mark between them blocks it.
std::u32string Composed(const std::u32string& codes) {
  std::u32string out;
  out.reserve(codes.size());
  size_t starter = 0;
  bool have_starter = false;
  int last_class = -1;  // the class of the last character kept after the starter, -1 for none
  for (const char32_t code : codes) {
    const uint32_t c = static_cast<uint32_t>(code);
    const int combining = CanonicalCombiningClass(c);
    if (have_starter && (last_class == -1 || last_class < combining)) {
      const uint32_t joined = Compose(static_cast<uint32_t>(out[starter]), c);
      if (joined != 0) {
        out[starter] = static_cast<char32_t>(joined);
        continue;
      }
    }
    if (combining == 0) {
      starter = out.size();
      have_starter = true;
      last_class = -1;
    } else {
      last_class = combining;
    }
    out.push_back(code);
  }
  return out;
}

}  // namespace

uint8_t CanonicalCombiningClass(uint32_t code) {
  const auto run = std::lower_bound(internal::kCombiningRuns.begin(), internal::kCombiningRuns.end(), code,
                                    [](const internal::CombiningRun& r, uint32_t c) { return r.last < c; });
  return run != internal::kCombiningRuns.end() && code >= run->first ? run->value : 0;
}

bool IsDefaultIgnorable(uint32_t code) {
  const auto run = std::lower_bound(internal::kDefaultIgnorable.begin(), internal::kDefaultIgnorable.end(), code,
                                    [](const internal::IgnorableRun& r, uint32_t c) { return r.last < c; });
  return run != internal::kDefaultIgnorable.end() && code >= run->first;
}

std::optional<uint32_t> FirstDefaultIgnorable(std::string_view text) {
  if (IsAscii(text)) return std::nullopt;
  const std::optional<std::u32string> codes = Decode(text);
  if (!codes) return std::nullopt;
  for (const char32_t code : *codes) {
    if (IsDefaultIgnorable(static_cast<uint32_t>(code))) return static_cast<uint32_t>(code);
  }
  return std::nullopt;
}

std::optional<std::string> ToNfd(std::string_view text) {
  if (IsAscii(text)) return std::string(text);
  const std::optional<std::u32string> codes = Decode(text);
  if (!codes) return std::nullopt;
  return Encode(Decomposed(*codes));
}

std::optional<std::string> ToNfc(std::string_view text) {
  if (IsAscii(text)) return std::string(text);
  const std::optional<std::u32string> codes = Decode(text);
  if (!codes) return std::nullopt;
  return Encode(Composed(Decomposed(*codes)));
}

bool IsNfc(std::string_view text) {
  const std::optional<std::string> composed = ToNfc(text);
  return composed && *composed == text;
}

std::optional<std::string> CaselessKey(std::string_view text) {
  if (IsAscii(text)) {
    std::string key(text);
    for (char& c : key) {
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return key;
  }
  const std::optional<std::u32string> codes = Decode(text);
  if (!codes) return std::nullopt;
  std::u32string folded;
  folded.reserve(codes->size());
  for (const char32_t code : Decomposed(*codes)) {
    std::array<uint32_t, 3> to{};
    const size_t count = FullCaseFold(static_cast<uint32_t>(code), to);
    for (size_t i = 0; i < count; ++i) folded.push_back(static_cast<char32_t>(to[i]));
  }
  return Encode(Decomposed(folded));
}

}  // namespace crescent::config
