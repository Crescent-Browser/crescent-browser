// Copyright 2026 Crescent Authors. MIT License.
// A portable TOML 1.0.0 library for Crescent's config files (issues #279, #281, #282): a parser, a value model, a serializer, an overlay merge, and a
// comment-preserving editor (text in, text out). C++20, standard library only, no Chromium, no exceptions, no file I/O, no locale-dependent calls.
//
// Everything here works on bytes in memory. Reading and writing files (symlink and read-only checks, backups, atomic writes) is the loader's job, not this library's.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <map>
#include <utility>
#include <vector>

namespace crescent::config {

using Path = std::vector<std::string>;  // a key path; a vector because a key may itself contain dots

enum class Type { kString, kInteger, kFloat, kBool, kDateTime, kArray, kTable };
enum class DateTimeKind { kOffsetDateTime, kLocalDateTime, kLocalDate, kLocalTime };

// One TOML value. Tables keep their keys in insertion order. Plain value semantics (copy = deep copy).
class Value {
 public:
  Value() = default;  // an empty table
  static Value MakeString(std::string s);
  static Value MakeInteger(int64_t v);
  static Value MakeFloat(double v);
  static Value MakeBool(bool v);
  static Value MakeArray();
  static Value MakeTable();
  // A JSON `null` that sits where a list item is (jsonc.h). TOML has none. It is a table with no entries that says it is null, so code that only looks for tables never
  // sees it; code that reads a list of entries asks IsNull() first and refuses that one item.
  static Value MakeNull();
  // A date or time such as 1979-05-27T07:32:00Z, 1979-05-27, 07:32:00. The text is validated and kept as written. Returns false (and leaves *out alone) if invalid.
  static bool MakeDateTime(std::string_view text, Value* out);

  Type type() const { return type_; }
  bool IsString() const { return type_ == Type::kString; }
  bool IsInteger() const { return type_ == Type::kInteger; }
  bool IsFloat() const { return type_ == Type::kFloat; }
  bool IsBool() const { return type_ == Type::kBool; }
  bool IsDateTime() const { return type_ == Type::kDateTime; }
  bool IsArray() const { return type_ == Type::kArray; }
  bool IsTable() const { return type_ == Type::kTable && !null_; }
  bool IsNull() const { return null_; }

  // Typed accessors: only valid when the type matches.
  const std::string& string_value() const { return str_; }
  int64_t integer_value() const { return int_; }
  double float_value() const { return dbl_; }
  bool bool_value() const { return bool_; }
  DateTimeKind datetime_kind() const { return dt_kind_; }
  const std::string& datetime_text() const { return str_; }

  // Arrays and tables: the number of elements or entries.
  size_t size() const { return items_.size(); }
  // Array element i, or table value i (in insertion order).
  const Value& item(size_t i) const { return items_[i]; }
  Value& item(size_t i) { return items_[i]; }
  void Append(Value v) { items_.push_back(std::move(v)); }  // arrays

  // Tables.
  const std::string& key(size_t i) const { return keys_[i]; }
  const Value* Find(std::string_view key) const;
  Value* Find(std::string_view key);
  // Inserts at the end, or replaces in place (keeping the key's position). Returns the stored value, valid until the next change.
  Value& Set(std::string_view key, Value v);
  bool Erase(std::string_view key);

  // Path lookup through tables only (an array on the way ends the lookup). Null when absent.
  const Value* Get(const Path& path) const;
  std::optional<std::string> GetString(const Path& path) const;
  std::optional<int64_t> GetInteger(const Path& path) const;
  std::optional<double> GetDouble(const Path& path) const;  // a float, or an integer converted
  std::optional<bool> GetBool(const Path& path) const;

 private:
  Type type_ = Type::kTable;
  bool bool_ = false;
  bool null_ = false;
  DateTimeKind dt_kind_ = DateTimeKind::kLocalDate;
  int64_t int_ = 0;
  double dbl_ = 0;
  std::string str_;                // string value, or the date-time text
  std::vector<Value> items_;       // array elements, or table values (parallel to keys_)
  std::vector<std::string> keys_;  // table keys
  std::map<std::string, size_t, std::less<>> index_;
};

// Structural equality. Tables compare without regard to key order; NaN equals NaN of the same sign; -0.0 differs from 0.0.
bool Equivalent(const Value& a, const Value& b);
// Equivalent, and every table lists its keys in the same order. For a file whose order says something, such as the widgets of equal `order`.
bool EquivalentInOrder(const Value& a, const Value& b);

// Which limit of ParseOptions stopped a parser, or that the text itself is wrong.
enum class ErrorKind { kSyntax, kTooLarge, kTooMany, kTooDeep };

struct Error {
  size_t line = 0;    // 1-based
  size_t column = 0;  // 1-based, in characters
  size_t offset = 0;  // byte offset
  std::string message;
  ErrorKind kind = ErrorKind::kSyntax;
};

struct ParseOptions {
  size_t max_bytes = 1u << 20;  // input size cap
  int max_depth = 64;           // nesting cap for arrays, inline tables, tables and dotted keys
  size_t max_values = 100000;   // how many values (every string, number, list, table and section) the file may hold; more is a parse error, so a small file of
                                // millions of tiny items cannot take the memory of the browser
  bool json_array_root = false; // ParseJsonc only: the top level may also be one [ ] list, and the result is then that list. Off, a top-level list is refused, as it
                                // is in commands.jsonc. The TOML parser ignores it. Nothing else in either parser changes
  bool name_keys = true;        // TOML only: an error about a key says which key when it is a plain word. Off, it says "a key" and nothing of what was written, for a
                                // reader whose messages may be pasted where a key could be a secret (the page files). Nothing else changes
  bool json_strict = false;     // ParseJsonc only, for what a program prints: RFC 8259 and nothing more (no comment, no comma after the last item, no empty text), and an
                                // object member whose value is null is kept, as Value::MakeNull(), for the reader's type checks to refuse
};

struct ParseResult {
  bool ok = false;
  Value value;  // the root table when ok
  Error error;  // when !ok
};

ParseResult Parse(std::string_view text, const ParseOptions& options = ParseOptions());

// Serializes one value in its one-line form (a table as an inline table). Returns false, with a reason in *error, for a string that is not valid UTF-8, a
// date-time whose text is not valid, or nesting deeper than 64.
bool Serialize(const Value& value, std::string* out, std::string* error = nullptr);
// A table as a document: plain keys first, then [tables] and [[arrays of tables]]. Output re-parses to an equivalent value.
bool SerializeDocument(const Value& root, std::string* out, std::string* error = nullptr);
// A key as it is written in TOML: bare when legal, else a quoted basic string.
std::string FormatKey(std::string_view key);

// Overlay merge. Tables merge key by key, recursively; any other user value (an array too) replaces the default; keys only in `user` are added. Keys keep the
// defaults' order, then the user's new ones. If either side is not a table the result is `user`. Pure.
Value Merge(const Value& defaults, const Value& user);

// ---- Comment-preserving editor ----

enum class EditStatus {
  kOk,
  kParseError,      // the input text is not valid TOML (nothing is edited)
  kInvalidArgument, // empty path, or a value that cannot be written
  kUnsupported,     // an edit the editor refuses to guess (arrays of tables, key/table conflicts, ...)
  kSelfCheckFailed, // the edit would not have produced the requested document; nothing is returned
};

// Which rule stopped an edit of a whole entry (RemoveTable, SetTable here, SetCommandEntry and RemoveCommandEntry in commands_edit.h). `message` says it in words.
// The edits of one key leave it at kNone.
enum class EditReason {
  kNone,
  kNotThere,       // status kOk, changed false: there was nothing to remove
  kDoesNotParse,   // the file has a mistake
  kTooLarge,       // the file, or what it would become, is over ParseOptions::max_bytes
  kTooMany,        // it would hold more values, or more entries, than its reader takes
  kTooDeep,        // the file, the path or a value is nested deeper than the parser takes
  kBadPath,        // an empty path, or a name that is not UTF-8
  kBadValue,       // a value the file's format or its reader does not take
  kNameTaken,      // the name, or one on the way to it, is a value and not a table; or a field has the name of a table
  kInlineTable,    // written as name = { ... }
  kDottedKeys,     // written as name.key = ...
  kArrayOfTables,  // [[name]]
  kSeveralPlaces,  // a part of the entry has a [header] of its own
  kImplied,        // only tables inside it are written, so there is nothing of its own to remove
  kOrder,          // the edit would change the order of the entries that stay
  kTwice,          // two entries have the id
  kNotAList,       // "commands" is not a list
  kSelfCheck,      // the new text did not read back as what was asked for
};

struct EditResult {
  EditStatus status = EditStatus::kOk;
  bool changed = false;  // false when the text is returned as it came in
  bool rewrote_table = false;  // the key is in an inline table, which was written again whole: bytes that are not the key's may have changed
  std::string text;      // the new text (the input, when !changed); empty unless status == kOk
  std::string message;   // why, when status != kOk
  Error parse_error;     // for kParseError
  EditReason reason = EditReason::kNone;
};

// Sets `path` to `value`. See README.md for the exact rules.
EditResult SetValue(std::string_view text, const Path& path, const Value& value);
// Adds keys to `table`, in one step: the text that SetValue gives for one after the other, with the file parsed once and not once for each. Refused as a whole when one of them is
// there already (kNameTaken), and when the table is written as name = { ... } (kInlineTable).
EditResult AddValues(std::string_view text, const Path& table, const std::vector<std::pair<std::string, Value>>& values);
// Removes the key at `path`. A key that is not there is not an error (changed = false). With `keep_comment`, a comment after the value stays, on a line of its own.
EditResult RemoveValue(std::string_view text, const Path& path, bool keep_comment = false);
// Gives the key at `from` the name `to`. Within one section only the key's own bytes change; a move to another table takes the value and the line's trailing
// comment with it (into an inline table: the comment follows that table on its line). A key that is not there is not an error (changed = false); a `to` that is
// already used, or under something that is not a table, is refused.
EditResult RenameValue(std::string_view text, const Path& from, const Path& to);

// ---- Whole tables: one entry such as [rule.<id>], [widget.<id>] or [menu.<id>] ----

// What a table inside the entry's table is. A rule's `pin_to = { ... }` is a field of the rule; [menu.work.ci] is a menu node of its own beside [menu.work].
enum class TablesInside {
  kFields,   // rules, widgets, panels, the tables of a mode
  kEntries,  // menus: they are left alone, and neither edit takes, gives or counts one
};

// Removes the table at `path`, written as [path]: its header, its keys and what stands between them, and the comment lines directly above the header (README.md says
// when those stay). Comments after its last key stay. A table that is not there is not an error (changed = false, reason kNotThere).
EditResult RemoveTable(std::string_view text, const Path& path, TablesInside inside);
// Makes the table at `path` hold exactly `values`: keys that are not in `values` go, those that differ get the new value in place, missing ones are added after the last
// key. A table that is not there is written at the end of the file. A table that already holds `values`, however it is written, is left as it is (changed = false).
EditResult SetTable(std::string_view text, const Path& path, const Value& values, TablesInside inside);

}  // namespace crescent::config
