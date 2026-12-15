// Copyright 2026 Crescent Authors. MIT License.
#include <algorithm>

#include "native/core/config/internal.h"

namespace crescent::config {
namespace {

constexpr int kMaxDepth = 64;

void AppendQuoted(std::string_view s, std::string* out) {
  static const char kHex[] = "0123456789ABCDEF";
  out->push_back('"');
  for (char ch : s) {
    const unsigned char c = static_cast<unsigned char>(ch);
    switch (c) {
      case '"': out->append("\\\""); break;
      case '\\': out->append("\\\\"); break;
      case '\b': out->append("\\b"); break;
      case '\t': out->append("\\t"); break;
      case '\n': out->append("\\n"); break;
      case '\f': out->append("\\f"); break;
      case '\r': out->append("\\r"); break;
      default:
        if (c < 0x20 || c == 0x7F) {
          out->append("\\u00");
          out->push_back(kHex[c >> 4]);
          out->push_back(kHex[c & 15]);
        } else {
          out->push_back(ch);
        }
    }
  }
  out->push_back('"');
}

bool Fail(std::string* error, const char* message) {
  if (error) *error = message;
  return false;
}

bool WriteValue(const Value& v, int depth, std::string* out, std::string* error) {
  if (depth > kMaxDepth) return Fail(error, "nesting is too deep");
  switch (v.type()) {
    case Type::kString:
      if (!internal::ValidUtf8(v.string_value())) return Fail(error, "a string is not valid UTF-8");
      AppendQuoted(v.string_value(), out);
      return true;
    case Type::kInteger: out->append(std::to_string(v.integer_value())); return true;
    case Type::kFloat: out->append(internal::FloatToml(v.float_value())); return true;
    case Type::kBool: out->append(v.bool_value() ? "true" : "false"); return true;
    case Type::kDateTime: {
      Value check;
      if (!Value::MakeDateTime(v.datetime_text(), &check)) return Fail(error, "a date-time is not valid");
      out->append(v.datetime_text());
      return true;
    }
    case Type::kArray: {
      out->push_back('[');
      for (size_t i = 0; i < v.size(); ++i) {
        if (i) out->append(", ");
        if (!WriteValue(v.item(i), depth + 1, out, error)) return false;
      }
      out->push_back(']');
      return true;
    }
    case Type::kTable: {
      if (v.size() == 0) { out->append("{}"); return true; }
      out->append("{ ");
      for (size_t i = 0; i < v.size(); ++i) {
        if (i) out->append(", ");
        if (!internal::ValidUtf8(v.key(i))) return Fail(error, "a key is not valid UTF-8");
        out->append(FormatKey(v.key(i)));
        out->append(" = ");
        if (!WriteValue(v.item(i), depth + 1, out, error)) return false;
      }
      out->append(" }");
      return true;
    }
  }
  return false;
}

bool IsTableArray(const Value& v) {
  if (!v.IsArray() || v.size() == 0) return false;
  for (size_t i = 0; i < v.size(); ++i) if (!v.item(i).IsTable()) return false;
  return true;
}

std::string HeaderPath(const Path& path) {
  std::string s;
  for (size_t i = 0; i < path.size(); ++i) {
    if (i) s.push_back('.');
    s += FormatKey(path[i]);
  }
  return s;
}

// Writes one table's own keys, then its sub-tables.
bool WriteTable(const Value& t, const Path& path, int depth, std::string* out, std::string* error) {
  if (depth > kMaxDepth) return Fail(error, "nesting is too deep");
  for (size_t i = 0; i < t.size(); ++i) {
    const Value& v = t.item(i);
    if (v.IsTable() || IsTableArray(v)) continue;
    if (!internal::ValidUtf8(t.key(i))) return Fail(error, "a key is not valid UTF-8");
    out->append(FormatKey(t.key(i)));
    out->append(" = ");
    if (!WriteValue(v, depth + 1, out, error)) return false;
    out->push_back('\n');
  }
  for (size_t i = 0; i < t.size(); ++i) {
    const Value& v = t.item(i);
    Path child = path;
    child.push_back(t.key(i));
    if (v.IsTable()) {
      if (!out->empty()) out->push_back('\n');
      out->append("[" + HeaderPath(child) + "]\n");
      if (!WriteTable(v, child, depth + 1, out, error)) return false;
    } else if (IsTableArray(v)) {
      for (size_t k = 0; k < v.size(); ++k) {
        if (!out->empty()) out->push_back('\n');
        out->append("[[" + HeaderPath(child) + "]]\n");
        if (!WriteTable(v.item(k), child, depth + 2, out, error)) return false;
      }
    }
  }
  return true;
}

}  // namespace

std::string FormatKey(std::string_view key) {
  bool bare = !key.empty();
  for (char c : key) if (!internal::IsBareKeyChar(static_cast<unsigned char>(c))) bare = false;
  if (bare) return std::string(key);
  std::string out;
  AppendQuoted(key, &out);
  return out;
}

bool Serialize(const Value& value, std::string* out, std::string* error) {
  std::string text;
  if (!WriteValue(value, 0, &text, error)) return false;
  *out = std::move(text);
  return true;
}

bool SerializeDocument(const Value& root, std::string* out, std::string* error) {
  if (!root.IsTable()) return Fail(error, "the document root must be a table");
  std::string text;
  if (!WriteTable(root, Path(), 0, &text, error)) return false;
  *out = std::move(text);
  return true;
}

}  // namespace crescent::config
