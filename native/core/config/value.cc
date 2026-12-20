// Copyright 2026 Crescent Authors. MIT License.
#include <cmath>
#include <utility>

#include "native/core/config/internal.h"
#include "native/core/config/toml.h"

namespace crescent::config {

Value Value::MakeString(std::string s) { Value v; v.type_ = Type::kString; v.str_ = std::move(s); return v; }
Value Value::MakeInteger(int64_t i) { Value v; v.type_ = Type::kInteger; v.int_ = i; return v; }
Value Value::MakeFloat(double d) { Value v; v.type_ = Type::kFloat; v.dbl_ = d; return v; }
Value Value::MakeBool(bool b) { Value v; v.type_ = Type::kBool; v.bool_ = b; return v; }
Value Value::MakeArray() { Value v; v.type_ = Type::kArray; return v; }
Value Value::MakeTable() { return Value(); }
Value Value::MakeNull() { Value v; v.null_ = true; return v; }

bool Value::MakeDateTime(std::string_view text, Value* out) {
  size_t end = 0;
  DateTimeKind kind = DateTimeKind::kLocalDate;
  const char* message = nullptr;
  if (!internal::MatchDateTime(text, 0, &end, &kind, &message) || end != text.size()) return false;
  Value v;
  v.type_ = Type::kDateTime;
  v.dt_kind_ = kind;
  v.str_ = std::string(text);
  *out = std::move(v);
  return true;
}

const Value* Value::Find(std::string_view key) const {
  if (type_ != Type::kTable) return nullptr;
  auto it = index_.find(key);
  return it == index_.end() ? nullptr : &items_[it->second];
}

Value* Value::Find(std::string_view key) {
  if (type_ != Type::kTable) return nullptr;
  auto it = index_.find(key);
  return it == index_.end() ? nullptr : &items_[it->second];
}

Value& Value::Set(std::string_view key, Value v) {
  std::string k(key);
  auto it = index_.find(k);
  if (it != index_.end()) {
    items_[it->second] = std::move(v);
    return items_[it->second];
  }
  index_.emplace(k, items_.size());
  keys_.push_back(std::move(k));
  items_.push_back(std::move(v));
  return items_.back();
}

bool Value::Erase(std::string_view key) {
  auto it = index_.find(key);
  if (it == index_.end()) return false;
  const size_t at = it->second;
  keys_.erase(keys_.begin() + static_cast<std::ptrdiff_t>(at));
  items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(at));
  index_.clear();
  for (size_t i = 0; i < keys_.size(); ++i) index_.emplace(keys_[i], i);
  return true;
}

const Value* Value::Get(const Path& path) const {
  const Value* v = this;
  for (const std::string& part : path) {
    if (!v->IsTable()) return nullptr;
    v = v->Find(part);
    if (!v) return nullptr;
  }
  return v;
}

std::optional<std::string> Value::GetString(const Path& path) const {
  const Value* v = Get(path);
  if (!v || !v->IsString()) return std::nullopt;
  return v->string_value();
}

std::optional<int64_t> Value::GetInteger(const Path& path) const {
  const Value* v = Get(path);
  if (!v || !v->IsInteger()) return std::nullopt;
  return v->integer_value();
}

std::optional<double> Value::GetDouble(const Path& path) const {
  const Value* v = Get(path);
  if (!v) return std::nullopt;
  if (v->IsFloat()) return v->float_value();
  if (v->IsInteger()) return static_cast<double>(v->integer_value());
  return std::nullopt;
}

std::optional<bool> Value::GetBool(const Path& path) const {
  const Value* v = Get(path);
  if (!v || !v->IsBool()) return std::nullopt;
  return v->bool_value();
}

bool Equivalent(const Value& a, const Value& b) {
  if (a.type() != b.type() || a.IsNull() != b.IsNull()) return false;
  switch (a.type()) {
    case Type::kString: return a.string_value() == b.string_value();
    case Type::kInteger: return a.integer_value() == b.integer_value();
    case Type::kFloat: {
      const double x = a.float_value(), y = b.float_value();
      if (std::isnan(x) || std::isnan(y)) return std::isnan(x) && std::isnan(y) && std::signbit(x) == std::signbit(y);
      return x == y && std::signbit(x) == std::signbit(y);
    }
    case Type::kBool: return a.bool_value() == b.bool_value();
    case Type::kDateTime: return a.datetime_kind() == b.datetime_kind() && a.datetime_text() == b.datetime_text();
    case Type::kArray:
      if (a.size() != b.size()) return false;
      for (size_t i = 0; i < a.size(); ++i) if (!Equivalent(a.item(i), b.item(i))) return false;
      return true;
    case Type::kTable:
      if (a.size() != b.size()) return false;
      for (size_t i = 0; i < a.size(); ++i) {
        const Value* other = b.Find(a.key(i));
        if (!other || !Equivalent(a.item(i), *other)) return false;
      }
      return true;
  }
  return false;
}

bool EquivalentInOrder(const Value& a, const Value& b) {
  if (!Equivalent(a, b)) return false;  // so both have the same type, size and keys
  if (!a.IsTable() && !a.IsArray()) return true;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a.IsTable() && a.key(i) != b.key(i)) return false;
    if (!EquivalentInOrder(a.item(i), b.item(i))) return false;
  }
  return true;
}

namespace {
Value MergeAt(const Value& defaults, const Value& user, int depth) {
  if (!defaults.IsTable() || !user.IsTable() || depth > 256) return user;
  Value out = defaults;
  for (size_t i = 0; i < user.size(); ++i) {
    const Value* base = out.Find(user.key(i));
    if (base) {
      Value merged = MergeAt(*base, user.item(i), depth + 1);
      out.Set(user.key(i), std::move(merged));
    } else {
      out.Set(user.key(i), user.item(i));
    }
  }
  return out;
}
}  // namespace

Value Merge(const Value& defaults, const Value& user) { return MergeAt(defaults, user, 0); }

}  // namespace crescent::config
