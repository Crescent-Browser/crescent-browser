// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/keychain_namespace.h"

#include <algorithm>

#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/values.h"

namespace crescent::keychain {
namespace {

constexpr size_t kMaxNameLength = 128;
constexpr char kPrefix[] = "com.crescentbrowser.macos";

// Matches `id` or `id` + "." + anything.
bool IsBundleOrChild(std::string_view bundle_id, std::string_view id) {
  return bundle_id == id ||
         (bundle_id.size() > id.size() + 1 && bundle_id.substr(0, id.size()) == id && bundle_id[id.size()] == '.');
}

// The distinct valid items, in the order found.
void AddChoice(std::vector<Item>& choices, const Record& record) {
  if (record.read != Read::kValid) return;
  if (std::ranges::any_of(choices, [&](const Item& item) { return SameItem(item, record.item); })) return;
  choices.push_back(record.item);
}

Decision StopWith(Stop reason, std::vector<Item> choices) {
  Decision decision;
  decision.stop = true;
  decision.reason = reason;
  decision.choices = std::move(choices);
  return decision;
}

Decision Select(const Item& item, bool write_primary, bool write_backup_primary) {
  Decision decision;
  decision.item = item;
  decision.write_primary = write_primary;
  decision.write_backup_primary = write_backup_primary;
  return decision;
}

std::vector<const Record*> AllBackups(const Backups& backups) {
  std::vector<const Record*> out{&backups.local_state};
  for (const auto& record : backups.profiles) out.push_back(&record);
  return out;
}

// Every item named anywhere in the records, for a conflict's buttons.
std::vector<Item> ConflictChoices(const Record& primary, const Record& backup_primary, const Backups& backups) {
  std::vector<Item> choices;
  AddChoice(choices, primary);
  AddChoice(choices, backup_primary);
  for (const Record* record : AllBackups(backups)) AddChoice(choices, *record);
  return choices;
}

// Which entries a never-used directory holds at the hook (measured; see the
// design's allowlist table).
bool IsAllowedEntry(const Entry& entry, bool default_dir) {
  static constexpr std::string_view kFiles[] = {"SingletonCookie", "SingletonLock", "SingletonSocket", "Variations",
                                                "chrome_debug.log"};
  if (!entry.directory) return std::ranges::find(kFiles, entry.name) != std::end(kFiles);
  if (entry.name == "BrowserMetrics") {
    return std::ranges::all_of(entry.children, [](const Entry& child) {
      return !child.directory && child.name.starts_with("BrowserMetrics-") && child.name.ends_with(".pma");
    });
  }
  // Crash reports from every user-data directory of this build land here, so
  // what the database holds says nothing about this directory's use.
  if (entry.name == "Crashpad" && default_dir) {
    static constexpr std::string_view kDatabase[] = {"new", "pending", "completed", "attachments"};
    return std::ranges::all_of(entry.children, [](const Entry& child) {
      if (!child.directory) return child.name == "settings.dat";
      return std::ranges::find(kDatabase, child.name) != std::end(kDatabase);
    });
  }
  return false;
}

}  // namespace

bool SameItem(const Item& a, const Item& b) {
  return a.service == b.service && a.account == b.account;
}

Item LegacyItem() {
  return {"Chromium Safe Storage", "Chromium", Namespace::kLegacy};
}

std::optional<Item> NamesForBundle(std::string_view bundle_id) {
  const std::string prefix(kPrefix);
  if (bundle_id == prefix) return Item{"Crescent Safe Storage", "Crescent", Namespace::kCrescent};
  if (IsBundleOrChild(bundle_id, prefix + ".qa"))
    return Item{"Crescent QA Safe Storage", "Crescent QA", Namespace::kCrescent};
  if (IsBundleOrChild(bundle_id, prefix + ".dev"))
    return Item{"Crescent Dev Safe Storage", "Crescent Dev", Namespace::kCrescent};
  return std::nullopt;
}

Record AbsentRecord() {
  return {};
}

Record UnknownRecord() {
  return {Read::kUnknown, {}};
}

bool IsValidName(std::string_view name) {
  return !name.empty() && name.size() <= kMaxNameLength &&
         std::ranges::all_of(name, [](char c) { return c >= 0x20 && c <= 0x7E; });
}

Record ParseRecord(std::string_view json) {
  const auto value = base::JSONReader::Read(json, base::JSON_PARSE_RFC);
  if (!value || !value->is_dict()) return UnknownRecord();
  const base::DictValue& dict = value->GetDict();
  const auto version = dict.FindInt("version");
  const std::string* service = dict.FindString("service");
  const std::string* account = dict.FindString("account");
  const std::string* ns = dict.FindString("namespace");
  if (version != 1 || !service || !account || !ns || !IsValidName(*service) || !IsValidName(*account))
    return UnknownRecord();
  Record record;
  record.read = Read::kValid;
  record.item.service = *service;
  record.item.account = *account;
  if (*ns == "crescent") record.item.ns = Namespace::kCrescent;
  else if (*ns == "legacy") record.item.ns = Namespace::kLegacy;
  else return UnknownRecord();
  return record;
}

std::string SerializeRecord(const Item& item) {
  base::DictValue dict;
  dict.Set("version", 1);
  dict.Set("service", item.service);
  dict.Set("account", item.account);
  dict.Set("namespace", item.ns == Namespace::kLegacy ? "legacy" : "crescent");
  return base::WriteJson(dict).value_or(std::string());
}

bool IsFresh(bool local_state_created_new, const Listing& listing, bool default_dir) {
  if (!local_state_created_new || !listing.ok) return false;
  return std::ranges::all_of(listing.entries, [&](const Entry& entry) { return IsAllowedEntry(entry, default_dir); });
}

bool NeedsBackups(const Record& primary, const Record& backup_primary) {
  return !(primary.read == Read::kValid && backup_primary.read == Read::kValid &&
           SameItem(primary.item, backup_primary.item));
}

Decision Decide(const Record& primary, const Record& backup_primary, const Backups& backups, bool fresh,
                const std::optional<Item>& names, std::optional<std::string_view> switch_value) {
  const Read a = primary.read;
  const Read b = backup_primary.read;
  // 1. Both primaries name the same item.
  if (!NeedsBackups(primary, backup_primary)) return Select(primary.item, false, false);
  // 2. A primary that can't be read, or two that disagree.
  if (a == Read::kUnknown || b == Read::kUnknown || (a == Read::kValid && b == Read::kValid))
    return StopWith(Stop::kConflict, ConflictChoices(primary, backup_primary, backups));
  const auto backup_list = AllBackups(backups);
  // 3. One primary left: kept only if no backup contradicts it.
  if (a == Read::kValid || b == Read::kValid) {
    const Item& survivor = a == Read::kValid ? primary.item : backup_primary.item;
    const bool agree = std::ranges::all_of(backup_list, [&](const Record* record) {
      return record->read == Read::kAbsent || (record->read == Read::kValid && SameItem(record->item, survivor));
    });
    if (!agree) return StopWith(Stop::kConflict, ConflictChoices(primary, backup_primary, backups));
    return Select(survivor, a != Read::kValid, b != Read::kValid);
  }
  // 4. No primary: the backups, if they all agree.
  std::vector<Item> found;
  bool unknown = false;
  for (const Record* record : backup_list) {
    unknown |= record->read == Read::kUnknown;
    AddChoice(found, *record);
  }
  if (unknown || found.size() > 1) return StopWith(Stop::kConflict, std::move(found));
  if (found.size() == 1) return Select(found.front(), true, true);
  // No record anywhere.
  if (fresh) return names ? Select(*names, true, true) : StopWith(Stop::kUnknownBuild, {});
  // A used directory without records: only an explicit choice.
  if (switch_value) {
    Decision decision;
    if (*switch_value == "legacy") {
      decision = Select(LegacyItem(), true, true);
    } else if (*switch_value == "crescent") {
      decision = names ? Select(*names, true, true) : StopWith(Stop::kUnknownBuild, {});
    } else {
      decision = StopWith(Stop::kUnrecorded, {});
    }
    decision.used_switch = true;
    if (decision.stop && decision.reason == Stop::kUnrecorded) {
      decision.choices.push_back(LegacyItem());
      if (names) decision.choices.push_back(*names);
    }
    return decision;
  }
  std::vector<Item> choices{LegacyItem()};
  if (names) choices.push_back(*names);
  return StopWith(Stop::kUnrecorded, std::move(choices));
}

}  // namespace crescent::keychain
