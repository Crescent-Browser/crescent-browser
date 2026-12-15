// Copyright 2026 Crescent Authors. MIT License.
// A small JSON value with the strict parser and canonical writer of protocol v2 (SPEC 2.1). Standard library only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace crescent::sync {

// Thrown inside the core for any refusal; the C boundary and the Hub turn it into {"ok":false,"error":code}.
class ProtocolError : public std::runtime_error {
 public:
  ProtocolError(std::string code, const std::string& message = std::string())
      : std::runtime_error(message.empty() ? code : message), code_(std::move(code)) {}
  const std::string& code() const { return code_; }
 private:
  std::string code_;
};

class Json {
 public:
  enum class Type { kNull, kBool, kInt, kString, kArray, kObject };
  using Array = std::vector<Json>;
  using Member = std::pair<std::string, Json>;
  using Object = std::vector<Member>;  // insertion order; the canonical writer sorts

  Json() = default;
  Json(std::nullptr_t) {}
  Json(bool v) : type_(Type::kBool), bool_(v) {}
  Json(int v) : type_(Type::kInt), int_(v) {}
  Json(int64_t v) : type_(Type::kInt), int_(v) {}
  Json(size_t v) : type_(Type::kInt), int_(static_cast<int64_t>(v)) {}
  Json(const char* v) : type_(Type::kString), string_(v) {}
  Json(std::string v) : type_(Type::kString), string_(std::move(v)) {}
  static Json MakeArray() { Json j; j.type_ = Type::kArray; return j; }
  static Json MakeObject() { Json j; j.type_ = Type::kObject; return j; }

  Type type() const { return type_; }
  bool is_null() const { return type_ == Type::kNull; }
  bool is_bool() const { return type_ == Type::kBool; }
  bool is_int() const { return type_ == Type::kInt; }
  bool is_string() const { return type_ == Type::kString; }
  bool is_array() const { return type_ == Type::kArray; }
  bool is_object() const { return type_ == Type::kObject; }

  bool as_bool() const { return bool_; }
  int64_t as_int() const { return int_; }
  const std::string& as_string() const { return string_; }
  const Array& items() const { return array_; }
  Array& items() { return array_; }
  const Object& members() const { return object_; }
  Object& members() { indexed_ = false; return object_; }  // the caller may add or reorder members: the key index is rebuilt on the next lookup

  // Object access. Get returns nullptr when absent.
  const Json* Get(const std::string& key) const;
  Json* Get(const std::string& key);
  bool Has(const std::string& key) const { return Get(key) != nullptr; }
  // Set replaces an existing member or appends.
  Json& Set(const std::string& key, Json value);
  Json& Push(Json value) { array_.push_back(std::move(value)); return array_.back(); }
  void Erase(const std::string& key);

  friend bool operator==(const Json& a, const Json& b);
  friend bool operator!=(const Json& a, const Json& b) { return !(a == b); }

 private:
  Type type_ = Type::kNull;
  bool bool_ = false;
  int64_t int_ = 0;
  std::string string_;
  Array array_;
  Object object_;
  // lookups in an object of more than a few members use a key index, built on demand (a history collection can hold tens of thousands of keys)
  mutable std::unordered_map<std::string, size_t> index_;
  mutable bool indexed_ = false;
};

constexpr int64_t kMaxSafeInteger = 9007199254740991LL;

struct ParseOptions {
  bool strict_keys = true;  // object keys must match ^[A-Za-z0-9_.:-]{1,64}$ (protocol objects); vector files relax it
  int max_depth = 64;       // containers nest at most this deep (the top-level value is depth 0); vector files wrap commands in more levels
};

// Strict parse (SPEC 2.1): throws ProtocolError("BAD_JSON") for duplicate keys, floats, exponents, leading zeros, -0,
// integers beyond +-(2^53-1), invalid UTF-8, lone surrogates, trailing data or nesting deeper than 64.
Json ParseJson(const std::string& text, const ParseOptions& options = ParseOptions());
// Canonical text. Throws ProtocolError("BAD_JSON") for a key that is not allowed or a string that is not valid UTF-8.
std::string CanonicalJson(const Json& value);
// The same with a deeper nesting allowance, for the host's own result wrappers (never for a signed or hashed object, which stays at 64).
std::string CanonicalJson(const Json& value, int max_depth);

bool KeyAllowed(const std::string& key);
bool ValidUtf8(const std::string& s);

}  // namespace crescent::sync
