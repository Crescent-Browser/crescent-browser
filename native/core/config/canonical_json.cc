// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/canonical_json.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "native/core/config/internal.h"

namespace crescent::config {
namespace {

constexpr int kMaxDepth = 64;
constexpr int64_t kMaxSafeInteger = 9007199254740991;

bool KeyAllowed(std::string_view key) {
  if (key.empty() || key.size() > 64) return false;
  for (const char c : key) {
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':' || c == '-';
    if (!ok) return false;
  }
  return true;
}

bool WriteString(std::string_view text, std::string& out) {
  if (!internal::ValidUtf8(text)) return false;
  static constexpr std::string_view kHex = "0123456789abcdef";
  out.push_back('"');
  for (const char byte : text) {
    const unsigned char c = static_cast<unsigned char>(byte);
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          out += "\\u00";
          out.push_back(kHex[c >> 4]);
          out.push_back(kHex[c & 15]);
        } else {
          out.push_back(byte);
        }
    }
  }
  out.push_back('"');
  return true;
}

bool Write(const Value& value, int depth, std::string& out) {
  if (depth > kMaxDepth) return false;
  if (value.IsNull()) {
    out += "null";
    return true;
  }
  switch (value.type()) {
    case Type::kBool:
      out += value.bool_value() ? "true" : "false";
      return true;
    case Type::kInteger:
      if (value.integer_value() > kMaxSafeInteger || value.integer_value() < -kMaxSafeInteger) return false;
      out += std::to_string(value.integer_value());
      return true;
    case Type::kString:
      return WriteString(value.string_value(), out);
    case Type::kArray:
      out.push_back('[');
      for (size_t i = 0; i < value.size(); ++i) {
        if (i != 0) out.push_back(',');
        if (!Write(value.item(i), depth + 1, out)) return false;
      }
      out.push_back(']');
      return true;
    case Type::kTable: {
      std::vector<size_t> order(value.size());
      for (size_t i = 0; i < order.size(); ++i) order[i] = i;
      std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return value.key(a) < value.key(b); });  // std::string compares bytes as unsigned
      out.push_back('{');
      for (size_t n = 0; n < order.size(); ++n) {
        if (n != 0) out.push_back(',');
        const std::string& key = value.key(order[n]);
        if (!KeyAllowed(key) || !WriteString(key, out)) return false;
        out.push_back(':');
        if (!Write(value.item(order[n]), depth + 1, out)) return false;
      }
      out.push_back('}');
      return true;
    }
    case Type::kFloat:
    case Type::kDateTime:
      return false;
  }
  return false;
}

}  // namespace

std::optional<std::string> CanonicalJson(const Value& value) {
  std::string out;
  if (!Write(value, 0, out)) return std::nullopt;
  return out;
}

}  // namespace crescent::config
