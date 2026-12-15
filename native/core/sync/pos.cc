// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/pos.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace crescent::sync {

const char kPosAlphabet[] = "0123456789abcdefghijklmnopqrstuvwxyz";

namespace {
int Digit(char c) { return c >= '0' && c <= '9' ? c - '0' : 10 + (c - 'a'); }
char DigitChar(int d) { return kPosAlphabet[d]; }
bool EndsInZero(const std::string& s) { return !s.empty() && s.back() == '0'; }
}  // namespace

namespace {
bool InAlphabet(const std::string& s) { for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'))) return false; return true; }
}  // namespace

std::string Midpoint(const std::string& a, const std::string* b) {
  if (!InAlphabet(a) || (b && (b->empty() || !InAlphabet(*b)))) throw ProtocolError("BAD_REQUEST", "keys use the characters 0-9a-z");
  if (b && !(a < *b)) throw ProtocolError("BAD_REQUEST", "a must sort before b");
  if (EndsInZero(a) || (b && EndsInZero(*b))) throw ProtocolError("BAD_REQUEST", "keys never end in 0");
  if (b) {
    size_t n = 0;
    while ((n < a.size() ? a[n] : '0') == (n < b->size() ? (*b)[n] : '\0')) ++n;
    if (n > 0) {
      const std::string rest = (n < b->size()) ? b->substr(n) : std::string();
      const std::string tail_a = n < a.size() ? a.substr(n) : std::string();
      return b->substr(0, n) + Midpoint(tail_a, &rest);
    }
  }
  const int da = a.empty() ? 0 : Digit(a[0]);
  const int db = b ? Digit((*b)[0]) : 36;
  if (db - da > 1) return std::string(1, DigitChar((da + db + 1) / 2));
  if (b && b->size() > 1) return b->substr(0, 1);
  return std::string(1, DigitChar(da)) + Midpoint(a.size() > 1 ? a.substr(1) : std::string(), nullptr);
}

std::string KeyBetween(const std::string* before, const std::string* after) {
  const std::string key = Midpoint(before ? *before : std::string(), after);
  if (key.size() > kMaxKey) throw ProtocolError("POS_EXHAUSTED", "no key of at most 24 characters fits");
  return key;
}

std::string KeyOf(const std::string& pos) { return pos.substr(0, pos.find('.')); }

bool ValidPos(const std::string& s) {
  if (s.empty() || s.size() > 64) return false;
  const size_t dot = s.find('.');
  const std::string key = s.substr(0, dot);
  auto digit = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'); };
  if (key.empty() || key.back() == '0') return false;
  for (char c : key) if (!digit(c)) return false;
  if (dot == std::string::npos) return true;
  const std::string suffix = s.substr(dot + 1);
  if (suffix.size() < 4 || suffix.size() > 8) return false;
  for (char c : suffix) if (!digit(c)) return false;
  return true;
}

std::string PosBetween(const std::string* before, const std::string* after, const std::string& suffix) {
  if (before && after && *before > *after) throw ProtocolError("BAD_REQUEST", "before must not sort after after");
  if (before && after && *before == *after) throw ProtocolError("POS_EXHAUSTED", "neighbours have the same position");
  const std::string kb = before ? KeyOf(*before) : std::string();
  const std::string ka = after ? KeyOf(*after) : std::string();
  if (before && after && kb == ka) throw ProtocolError("POS_EXHAUSTED", "neighbours share a key");
  const std::string pos = KeyBetween(before ? &kb : nullptr, after ? &ka : nullptr) + "." + suffix;
  if (!ValidPos(pos)) throw ProtocolError("BAD_REQUEST", "suffix must be 4-8 characters of 0-9a-z");
  return pos;
}

std::vector<std::string> Spread(size_t count) {
  std::vector<std::string> keys;
  if (count == 0) return keys;
  size_t length = 1;
  uint64_t space = 36;
  while (space < 4 * count) { ++length; space *= 36; }
  const uint64_t step = space / (count + 1);
  for (size_t i = 0; i < count; ++i) {
    uint64_t value = (i + 1) * step;
    if (value % 36 == 0) value += 1;
    std::string text;
    while (value > 0) { text.insert(text.begin(), DigitChar(static_cast<int>(value % 36))); value /= 36; }
    while (text.size() < length) text.insert(text.begin(), '0');
    keys.push_back(text);
  }
  return keys;
}

Json ReindexCommands(const std::vector<std::string>& ids, const std::string& parent) {
  const std::vector<std::string> keys = Spread(ids.size());
  Json commands = Json::MakeArray();
  Json ops = Json::MakeArray();
  for (size_t i = 0; i < ids.size(); ++i) {
    Json op = Json::MakeObject();
    op.Set("op", "node.move"); op.Set("id", ids[i]); op.Set("parent", parent); op.Set("pos", keys[i]);
    ops.Push(std::move(op));
    if (ops.items().size() == kMaxReindexOps) { commands.Push(std::move(ops)); ops = Json::MakeArray(); }
  }
  if (!ops.items().empty()) commands.Push(std::move(ops));
  return commands;
}

}  // namespace crescent::sync
