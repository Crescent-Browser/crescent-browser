// Copyright 2026 Crescent Authors. MIT License.
// UTF-8 checking, date-time grammar, and locale-free conversion between decimal text and doubles. Nothing here calls strtod, snprintf or a stream, so
// the C locale (or any other) can never change what a config file means.
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <string>

#include "native/core/config/internal.h"

namespace crescent::config::internal {

bool IsBareKeyChar(unsigned char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

void AppendUtf8(std::string* out, uint32_t cp) {
  if (cp < 0x80) {
    out->push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

bool ValidUtf8(std::string_view s, size_t* bad_offset) {
  size_t i = 0;
  const size_t n = s.size();
  auto bad = [&](size_t at) { if (bad_offset) *bad_offset = at; return false; };
  while (i < n) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { ++i; continue; }
    size_t len;
    uint32_t cp, min;
    if (c >= 0xC2 && c <= 0xDF) { len = 2; cp = c & 0x1F; min = 0x80; }
    else if (c >= 0xE0 && c <= 0xEF) { len = 3; cp = c & 0x0F; min = 0x800; }
    else if (c >= 0xF0 && c <= 0xF4) { len = 4; cp = c & 0x07; min = 0x10000; }
    else return bad(i);
    if (i + len > n) return bad(i);
    for (size_t k = 1; k < len; ++k) {
      const unsigned char cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xC0) != 0x80) return bad(i);
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return bad(i);
    i += len;
  }
  return true;
}

// ---- date-times ----

namespace {
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool Digits(std::string_view s, size_t p, size_t n) {
  if (p + n > s.size()) return false;
  for (size_t i = 0; i < n; ++i) if (!IsDigit(s[p + i])) return false;
  return true;
}
int Num(std::string_view s, size_t p, size_t n) {
  int v = 0;
  for (size_t i = 0; i < n; ++i) v = v * 10 + (s[p + i] - '0');
  return v;
}
bool Leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
int DaysIn(int y, int m) {
  static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return m == 2 && Leap(y) ? 29 : kDays[m - 1];
}
}  // namespace

bool MatchDateTime(std::string_view s, size_t pos, size_t* end, DateTimeKind* kind, const char** message) {
  size_t p = pos;
  bool has_date = false;
  auto fail = [&](const char* m) { *message = m; return false; };
  if (Digits(s, p, 4) && p + 4 < s.size() && s[p + 4] == '-') {
    if (!(Digits(s, p, 4) && p + 10 <= s.size() && s[p + 4] == '-' && Digits(s, p + 5, 2) && s[p + 7] == '-' && Digits(s, p + 8, 2))) return fail("invalid date");
    const int y = Num(s, p, 4), m = Num(s, p + 5, 2), d = Num(s, p + 8, 2);
    if (m < 1 || m > 12) return fail("invalid month");
    if (d < 1 || d > DaysIn(y, m)) return fail("invalid day");
    p += 10;
    has_date = true;
    *kind = DateTimeKind::kLocalDate;
    const bool delim = p < s.size() && (s[p] == 'T' || s[p] == 't' || (s[p] == ' ' && p + 1 < s.size() && IsDigit(s[p + 1])));
    if (!delim) { *end = p; return true; }
    ++p;
  } else if (!(Digits(s, p, 2) && p + 2 < s.size() && s[p + 2] == ':')) {
    return fail("invalid date or time");
  }
  // time: HH:MM:SS[.fraction]
  if (!(Digits(s, p, 2) && p + 8 <= s.size() && s[p + 2] == ':' && Digits(s, p + 3, 2) && s[p + 5] == ':' && Digits(s, p + 6, 2))) return fail("invalid time");
  const int hh = Num(s, p, 2), mm = Num(s, p + 3, 2), ss = Num(s, p + 6, 2);
  if (hh > 23) return fail("invalid hour");
  if (mm > 59) return fail("invalid minute");
  if (ss > 60) return fail("invalid second");
  p += 8;
  if (p < s.size() && s[p] == '.') {
    ++p;
    const size_t start = p;
    while (p < s.size() && IsDigit(s[p])) ++p;
    if (p == start) return fail("invalid fractional seconds");
  }
  *kind = has_date ? DateTimeKind::kLocalDateTime : DateTimeKind::kLocalTime;
  if (has_date && p < s.size()) {
    if (s[p] == 'Z' || s[p] == 'z') {
      ++p;
      *kind = DateTimeKind::kOffsetDateTime;
    } else if (s[p] == '+' || s[p] == '-') {
      if (!(Digits(s, p + 1, 2) && p + 6 <= s.size() && s[p + 3] == ':' && Digits(s, p + 4, 2))) return fail("invalid offset");
      if (Num(s, p + 1, 2) > 23 || Num(s, p + 4, 2) > 59) return fail("invalid offset");
      p += 6;
      *kind = DateTimeKind::kOffsetDateTime;
    }
  }
  *end = p;
  return true;
}

// ---- decimal text <-> double ----

namespace {
constexpr size_t kMaxDigits = 800;

// 0.d1 d2 ... * 10^dp, digits most significant first. No leading zero digit; trailing zeros are trimmed. `trunc` means non-zero digits were dropped.
struct Dec {
  std::vector<uint8_t> d;
  int dp = 0;
  bool trunc = false;

  void Trim() {
    size_t lead = 0;
    while (lead < d.size() && d[lead] == 0) ++lead;
    if (lead) { d.erase(d.begin(), d.begin() + static_cast<std::ptrdiff_t>(lead)); dp -= static_cast<int>(lead); }
    while (!d.empty() && d.back() == 0) d.pop_back();
    if (d.empty()) dp = 0;
  }
  void Cap() {
    if (d.size() > kMaxDigits) {
      for (size_t i = kMaxDigits; i < d.size(); ++i) if (d[i]) trunc = true;
      d.resize(kMaxDigits);
    }
  }
  // Multiply by 2^k, 0 < k <= 60.
  void ShiftLeft(int k) {
    uint64_t carry = 0;
    for (size_t i = d.size(); i-- > 0;) {
      const uint64_t x = (static_cast<uint64_t>(d[i]) << k) + carry;
      d[i] = static_cast<uint8_t>(x % 10);
      carry = x / 10;
    }
    std::vector<uint8_t> head;
    while (carry) { head.push_back(static_cast<uint8_t>(carry % 10)); carry /= 10; }
    if (!head.empty()) {
      std::reverse(head.begin(), head.end());
      d.insert(d.begin(), head.begin(), head.end());
      dp += static_cast<int>(head.size());
    }
    Cap();
    Trim();
  }
  // Divide by 2^k, 0 < k <= 60.
  void ShiftRight(int k) {
    const uint64_t mask = (uint64_t{1} << k) - 1;
    uint64_t r = 0;
    std::vector<uint8_t> out;
    out.reserve(d.size() + 8);
    for (uint8_t digit : d) {
      r = r * 10 + digit;
      out.push_back(static_cast<uint8_t>(r >> k));
      r &= mask;
    }
    while (r != 0) {
      if (out.size() >= kMaxDigits) { trunc = true; break; }
      r *= 10;
      out.push_back(static_cast<uint8_t>(r >> k));
      r &= mask;
    }
    d = std::move(out);
    Trim();
  }
  // The nearest integer (ties to even) of a value known to be below 2^54.
  uint64_t RoundedInteger() const {
    if (d.empty() || dp < 0) return 0;
    uint64_t n = 0;
    for (int i = 0; i < dp; ++i) n = n * 10 + (static_cast<size_t>(i) < d.size() ? d[static_cast<size_t>(i)] : 0);
    if (static_cast<size_t>(dp) < d.size()) {
      const uint8_t digit = d[static_cast<size_t>(dp)];
      const bool more = static_cast<size_t>(dp) + 1 < d.size() || trunc;
      if (digit > 5 || (digit == 5 && (more || (n & 1)))) ++n;
    }
    return n;
  }
};

bool ToDouble(Dec* x, double* out) {
  if (x->d.empty()) { *out = 0; return true; }
  if (x->dp > 310) return false;
  if (x->dp < -330) { *out = 0; return true; }
  int exp2 = 0;
  while (x->dp > 0) {
    const int n = std::min(60, std::max(1, x->dp * 3));
    x->ShiftRight(n);
    exp2 += n;
  }
  while (x->dp < 0 || (x->dp == 0 && !x->d.empty() && x->d[0] < 5)) {
    const int n = x->dp < 0 ? std::min(60, std::max(1, -x->dp * 3)) : 1;
    x->ShiftLeft(n);
    exp2 -= n;
  }
  int e = exp2 - 1;  // value = (2m) * 2^e with 2m in [1, 2)
  if (e < -1080) { *out = 0; return true; }
  if (e < -1022) {
    int n = -1022 - e;
    while (n > 0) { const int step = std::min(n, 60); x->ShiftRight(step); n -= step; }
    e = -1022;
  }
  if (e > 1023) return false;
  x->ShiftLeft(53);
  uint64_t mant = x->RoundedInteger();
  if (mant == (uint64_t{1} << 53)) {
    mant >>= 1;
    ++e;
    if (e > 1023) return false;
  }
  uint64_t bits;
  if (mant & (uint64_t{1} << 52)) bits = (static_cast<uint64_t>(e + 1023) << 52) | (mant & ((uint64_t{1} << 52) - 1));
  else bits = mant;  // subnormal (or zero)
  *out = std::bit_cast<double>(bits);
  return true;
}

// Exponent text to an int, saturating (anything beyond a million is either overflow or zero already).
int ExponentValue(std::string_view digits) {
  long long v = 0;
  for (char c : digits) {
    v = v * 10 + (c - '0');
    if (v > 1000000) return 1000000;
  }
  return static_cast<int>(v);
}
}  // namespace

bool DecimalToDouble(std::string_view int_digits, std::string_view frac_digits, bool exp_negative, std::string_view exp_digits, double* out) {
  Dec x;
  x.d.reserve(std::min<size_t>(int_digits.size() + frac_digits.size(), kMaxDigits + 1));
  size_t seen = 0, leading_zeros = 0;
  auto add = [&](char c) {
    const uint8_t digit = static_cast<uint8_t>(c - '0');
    ++seen;
    // Leading zeros only move the decimal point; counting them against the digit cap would drop the digits that matter (0.000…0001).
    if (x.d.empty() && digit == 0) { ++leading_zeros; return; }
    if (x.d.size() < kMaxDigits + 1) x.d.push_back(digit);
    else if (digit) x.trunc = true;
  };
  for (char c : int_digits) add(c);
  for (char c : frac_digits) add(c);
  const long long dp = static_cast<long long>(std::min<size_t>(int_digits.size(), 2000000)) -
                       static_cast<long long>(std::min<size_t>(leading_zeros, 2000000));
  x.dp = static_cast<int>(dp);
  const int e = ExponentValue(exp_digits);
  x.dp += exp_negative ? -e : e;
  x.Cap();
  x.Trim();
  return ToDouble(&x, out);
}

std::string FormatFloat(double v) {
  // Exact decimal expansion of |v|, then the shortest rounding that reads back as v.
  const uint64_t bits = std::bit_cast<uint64_t>(v);
  const bool neg = (bits >> 63) != 0;
  const int biased = static_cast<int>((bits >> 52) & 0x7FF);
  uint64_t mant = bits & ((uint64_t{1} << 52) - 1);
  std::string out = neg ? "-" : "";
  if (biased == 0 && mant == 0) return out + "0.0";
  int e2;
  if (biased == 0) { e2 = -1074; } else { mant |= (uint64_t{1} << 52); e2 = biased - 1075; }
  Dec exact;
  {
    std::string digits;
    for (uint64_t m = mant; m; m /= 10) digits.push_back(static_cast<char>('0' + m % 10));
    std::reverse(digits.begin(), digits.end());
    for (char c : digits) exact.d.push_back(static_cast<uint8_t>(c - '0'));
    exact.dp = static_cast<int>(digits.size());
    exact.Trim();
    int n = e2 < 0 ? -e2 : e2;
    while (n > 0) {
      const int step = std::min(n, 60);
      if (e2 < 0) exact.ShiftRight(step); else exact.ShiftLeft(step);
      n -= step;
    }
  }
  // Round to p significant digits for p = 1..17, take the first that reads back.
  std::string best;
  int best_dp = 0;
  const size_t total = exact.d.size();
  for (size_t p = 1; p <= 17; ++p) {
    std::string digits;
    int dp = exact.dp;
    if (p >= total) {
      for (uint8_t digit : exact.d) digits.push_back(static_cast<char>('0' + digit));
    } else {
      for (size_t i = 0; i < p; ++i) digits.push_back(static_cast<char>('0' + exact.d[i]));
      const uint8_t next = exact.d[p];
      const bool more = p + 1 < total;
      const bool last_odd = ((digits.back() - '0') & 1) != 0;
      if (next > 5 || (next == 5 && (more || last_odd))) {
        size_t i = digits.size();
        while (i > 0 && digits[i - 1] == '9') { digits[i - 1] = '0'; --i; }
        if (i == 0) { digits.insert(digits.begin(), '1'); digits.pop_back(); ++dp; }
        else ++digits[i - 1];
      }
    }
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    double back = 0;
    const bool ok = DecimalToDouble(digits, std::string_view(), dp - static_cast<int>(digits.size()) < 0,
                                    std::to_string(std::abs(dp - static_cast<int>(digits.size()))), &back);
    if (ok && back == std::abs(v)) { best = digits; best_dp = dp; break; }
    if (p == 17 || p >= total) { best = digits; best_dp = dp; break; }
  }
  // value = 0.best * 10^best_dp = best[0].best[1..] * 10^(best_dp - 1)
  const int x10 = best_dp - 1;
  if (x10 >= -5 && x10 < 16) {
    if (x10 >= 0) {
      std::string int_part = best.substr(0, std::min<size_t>(best.size(), static_cast<size_t>(x10) + 1));
      while (int_part.size() < static_cast<size_t>(x10) + 1) int_part.push_back('0');
      std::string frac = best.size() > static_cast<size_t>(x10) + 1 ? best.substr(static_cast<size_t>(x10) + 1) : "0";
      out += int_part + "." + frac;
    } else {
      out += "0." + std::string(static_cast<size_t>(-x10 - 1), '0') + best;
    }
  } else {
    out += best.substr(0, 1);
    if (best.size() > 1) out += "." + best.substr(1);
    out += "e";
    out += x10 < 0 ? "-" : "+";
    out += std::to_string(std::abs(x10));
  }
  return out;
}

std::string FloatToml(double v) {
  const uint64_t bits = std::bit_cast<uint64_t>(v);
  const bool neg = (bits >> 63) != 0;
  const uint64_t exp = (bits >> 52) & 0x7FF, mant = bits & ((uint64_t{1} << 52) - 1);
  if (exp == 0x7FF) {
    if (mant) return neg ? "-nan" : "nan";
    return neg ? "-inf" : "inf";
  }
  return FormatFloat(v);
}

}  // namespace crescent::config::internal
