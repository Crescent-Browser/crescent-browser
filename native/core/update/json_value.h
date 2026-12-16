// Copyright 2026 Crescent Authors. MIT License.
// A strict JSON reader (RFC 8259) for the update manifest and the release pointer: a repeated member name, invalid UTF-8, a lone surrogate, a
// number that is not finite, an integer beyond 2^53-1, trailing data and nesting deeper than 64 are all refused. C++20, standard library only.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace crescent::update::json {

struct Value {
  enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };
  Type type = Type::kNull;
  double number = 0;
  bool boolean = false;
  std::string string;
  std::vector<std::string> keys;  // of an object, in the order read; values[i] belongs to keys[i]
  std::vector<Value> values;      // of an object or an array

  bool is_string() const { return type == Type::kString; }
  bool is_array() const { return type == Type::kArray; }
  bool is_object() const { return type == Type::kObject; }
  const Value* Get(std::string_view key) const {
    for (size_t i = 0; i < keys.size(); ++i) {
      if (keys[i] == key) return &values[i];
    }
    return nullptr;
  }
};

bool IsDigit(char c);
bool IsLowerOrDigit(char c);
bool ValidUtf8(std::string_view text);
// True and `*out` set only for exactly one strict JSON value of valid UTF-8.
bool Parse(std::string_view text, Value* out);

}  // namespace crescent::update::json
