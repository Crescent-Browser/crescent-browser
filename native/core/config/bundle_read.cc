// Copyright 2026 Crescent Authors. MIT License.
// The format of a `.crescent-bundle` file, read: bundle.h says what is refused. Nothing here knows what an item means.
#include <algorithm>
#include <map>
#include <set>
#include <utility>

#include "native/core/config/base64.h"
#include "native/core/config/bundle.h"
#include "native/core/config/bundle_internal.h"
#include "native/core/config/internal.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/unicode_normalize.h"

namespace crescent::config {

namespace {

using bundle_internal::Contents;
using bundle_internal::Item;
using bundle_internal::Safe;

BundleRead Refuse(std::string problem) {
  BundleRead read;
  read.problem = std::move(problem);
  return read;
}

// The word in "kind": of this version or of a later one.
bool IsKindWord(std::string_view word) {
  if (word.empty() || word.size() > kMaxBundleKindBytes) return false;
  return std::all_of(word.begin(), word.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; });
}

// Whether every name is another file, and no name is also a folder of another, on a file system that ignores case or how an accent is put together.
bool AreDifferentFiles(const std::vector<BundleFile>& files) {
  std::map<std::string, std::string> folders;  // the key of each folder, and how it is written
  std::set<std::string> names;
  for (const BundleFile& file : files) {
    for (size_t slash = file.path.find('/'); slash != std::string::npos; slash = file.path.find('/', slash + 1)) {
      const std::string folder = file.path.substr(0, slash);
      const std::optional<std::string> key = CaselessKey(folder);
      if (!key || folders.emplace(*key, folder).first->second != folder) return false;
    }
    const std::optional<std::string> key = CaselessKey(file.path);
    if (!key || !names.insert(*key).second) return false;
  }
  return std::none_of(names.begin(), names.end(), [&](const std::string& name) { return folders.contains(name); });
}

// The files of an item. An empty answer is good; anything else is what is wrong.
std::string ReadFiles(const Value& value, std::vector<BundleFile>* files) {
  if (!value.IsTable() || value.size() == 0) return "its files are not an object with at least one file";
  if (value.size() > kMaxBundleItemFiles) return "it has more than " + std::to_string(kMaxBundleItemFiles) + " files";
  files->reserve(value.size());
  for (size_t i = 0; i < value.size(); ++i) {
    const std::string& path = value.key(i);
    if (const std::string why = CheckCodePath(path); !why.empty()) return "the name of its file " + PrintableCodeText(path) + " " + why;
    // Each folder of a path is compared with every other one, so their number has to be small.
    if (bundle_internal::IsTooDeep(path)) return "the name of its file " + PrintableCodeText(path) + " has more than " + std::to_string(kMaxBundleFolders) + " folders in it";
    const Value& file = value.item(i);
    if (!file.IsTable() || file.size() != 1 || !file.item(0).IsString()) return "its file " + PrintableCodeText(path) + " is not one \"text\" or one \"base64\"";
    const std::string& written = file.item(0).string_value();
    std::string bytes;
    if (file.key(0) == "text") {
      bytes = written;
    } else if (file.key(0) == "base64") {
      if (!DecodeBase64(written, &bytes) || EncodeBase64(bytes) != written) return "its file " + PrintableCodeText(path) + " is not base64 as it has to be written";
      // One spelling for one thing: a person who reads the file finds every text as text.
      if (internal::ValidUtf8(bytes)) return "its file " + PrintableCodeText(path) + " is text, and is written as base64";
    } else {
      return "its file " + PrintableCodeText(path) + " is not one \"text\" or one \"base64\"";
    }
    files->push_back({path, std::move(bytes)});
  }
  if (!AreDifferentFiles(*files)) return "two of its files have the same name on some systems";
  std::sort(files->begin(), files->end(), [](const BundleFile& a, const BundleFile& b) { return a.path < b.path; });
  return std::string();
}

std::string ReadItem(const Value& value, Item* item) {
  if (!value.IsTable()) return "it is not an object";
  const Value* kind = value.Find("kind");
  const Value* id = value.Find("id");
  if (!kind || !kind->IsString() || !IsKindWord(kind->string_value())) return "it has no \"kind\"";
  if (!id || !id->IsString() || id->string_value().empty()) return "it has no \"id\"";
  if (id->string_value().size() > kMaxBundleIdBytes) return "its \"id\" is longer than " + std::to_string(kMaxBundleIdBytes) + " bytes";
  item->kind_word = kind->string_value();
  item->id = id->string_value();
  item->kind = BundleKindFromName(item->kind_word);
  if (!item->kind) return std::string();  // a later version's: its other members are that version's to judge
  const bool files = bundle_internal::HasFiles(*item->kind);
  const Value* rest = value.Find(files ? "files" : "value");
  if (!rest || value.size() != 3) return std::string("it does not have exactly \"kind\", \"id\" and ") + (files ? "\"files\"" : "\"value\"");
  if (files) return ReadFiles(*rest, &item->files);
  item->value = *rest;
  return std::string();
}

}  // namespace

std::string_view BundleKindName(BundleKind kind) {
  switch (kind) {
    case BundleKind::kTheme: return "theme";
    case BundleKind::kBoost: return "boost";
    case BundleKind::kCommand: return "command";
    case BundleKind::kKey: return "key";
    case BundleKind::kMod: return "mod";
  }
  return "";
}

std::optional<BundleKind> BundleKindFromName(std::string_view name) {
  for (const BundleKind kind : {BundleKind::kTheme, BundleKind::kBoost, BundleKind::kCommand, BundleKind::kKey, BundleKind::kMod}) {
    if (name == BundleKindName(kind)) return kind;
  }
  return std::nullopt;
}

Bundle::Bundle() = default;
Bundle::Bundle(const Bundle&) = default;
Bundle::Bundle(Bundle&&) noexcept = default;
Bundle& Bundle::operator=(const Bundle&) = default;
Bundle& Bundle::operator=(Bundle&&) noexcept = default;
Bundle::~Bundle() = default;

size_t Bundle::size() const { return contents_ ? contents_->items.size() : 0; }

std::vector<BundleName> Bundle::FoldersToRead() const {
  std::vector<BundleName> names;
  for (const Item& item : bundle_internal::Access::Of(*this).items) {
    if (!item.kind || !bundle_internal::HasFiles(*item.kind) || !bundle_internal::CheckId(*item.kind, item.id).empty()) continue;
    names.push_back({*item.kind, item.id});
  }
  return names;
}

Bundle bundle_internal::Access::Make(std::shared_ptr<const Contents> contents) {
  Bundle bundle;
  bundle.contents_ = std::move(contents);
  return bundle;
}

const Contents& bundle_internal::Access::Of(const Bundle& bundle) {
  static const Contents* const kEmpty = new Contents();
  return bundle.contents_ ? *bundle.contents_ : *kEmpty;
}

BundleRead ReadBundle(std::string_view text) {
  if (text.size() > kMaxBundleBytes) return Refuse("The file is larger than " + std::to_string(kMaxBundleBytes / (1024 * 1024)) + " MB");
  // The parser passes over a byte order mark, which RFC 8259 does not allow.
  if (text.starts_with("\xEF\xBB\xBF")) return Refuse("This is not a file that Crescent made: it starts with a byte order mark");
  ParseOptions options;
  options.max_bytes = kMaxBundleBytes;
  options.max_depth = kMaxBundleDepth;
  options.max_values = kMaxBundleValues;
  options.json_strict = true;
  const ParseResult parsed = ParseJsonc(text, options);
  if (!parsed.ok) {
    return Refuse("This is not a file that Crescent made: line " + std::to_string(parsed.error.line) + ", column " + std::to_string(parsed.error.column) + ": " + Safe(parsed.error.message));
  }
  const Value* version = parsed.value.Find("crescentBundle");
  if (!version || !version->IsInteger() || version->integer_value() < 1) return Refuse("This is not a file that Crescent made: it has no \"crescentBundle\": 1");
  if (version->integer_value() > kBundleVersion) return Refuse("This file needs a newer Crescent");
  const Value* items = parsed.value.Find("items");
  if (!items || !items->IsArray() || parsed.value.size() != 2) return Refuse("This is not a file that Crescent made: it does not have exactly \"crescentBundle\" and \"items\"");
  if (items->size() == 0) return Refuse("There is nothing in this file");
  if (items->size() > kMaxBundleItems) return Refuse("The file has more than " + std::to_string(kMaxBundleItems) + " items");
  auto contents = std::make_shared<Contents>();
  contents->items.reserve(items->size());
  std::set<std::pair<std::string, std::string>> seen;
  for (size_t i = 0; i < items->size(); ++i) {
    Item item;
    std::string why = ReadItem(items->item(i), &item);
    if (why.empty() && !seen.emplace(item.kind_word, item.id).second) why = "an item before it has the same \"kind\" and \"id\"";
    if (!why.empty()) return Refuse("This is not a file that Crescent made: item " + std::to_string(i + 1) + ": " + why);
    contents->items.push_back(std::move(item));
  }
  BundleRead read;
  read.bundle = bundle_internal::Access::Make(std::move(contents));
  return read;
}

}  // namespace crescent::config
