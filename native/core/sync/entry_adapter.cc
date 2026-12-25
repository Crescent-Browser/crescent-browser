// Copyright 2026 Crescent Authors. MIT License.
// Entry sync's adapters (see entry_adapter.h).
#include "native/core/sync/entry_adapter.h"

#include <utility>

#include "native/core/config/canonical_json.h"
#include "native/core/config/loader.h"
#include "native/core/config/settings_map.h"
#include "native/core/config/toml.h"

namespace crescent::sync {

namespace {

// "appearance.tab_size" as its two parts.
config::Path SettingPathOf(const std::string& id) {
  const size_t dot = id.find('.');
  return {id.substr(0, dot), id.substr(dot + 1)};
}

// A setting is one plain value: what a file or a record may hold for it.
bool IsPlain(const config::Value& value) { return value.IsBool() || value.IsInteger() || value.IsString(); }

std::optional<config::Value> PlainValue(const std::string& canonical) {
  try {
    const Json json = ParseJson(canonical);
    if (json.is_bool()) return config::Value::MakeBool(json.as_bool());
    if (json.is_int()) return config::Value::MakeInteger(json.as_int());
    if (json.is_string()) return config::Value::MakeString(json.as_string());
  } catch (const ProtocolError&) {
  }
  return std::nullopt;
}

class SettingsAdapter : public EntryAdapter {
 public:
  SettingsAdapter() = default;
  ~SettingsAdapter() override = default;

  std::string FileName() const override { return config::kSettingsFileName; }

  bool Owns(const EntryKey& key) const override { return key.kind == EntryKind::kSetting && ParseEntryKey(FormatEntryKey(key)).has_value(); }

  std::optional<EntryListing> List(const std::string& text) const override {
    const config::ParseResult parsed = config::Parse(text);
    if (!parsed.ok) return std::nullopt;
    EntryListing listing;
    for (const std::string& id : SyncedSettings()) {
      const config::Path path = SettingPathOf(id);
      const config::Value* section = parsed.value.Find(path.front());
      if (!section) continue;
      EntryHere here;
      if (!section->IsTable()) {  // `appearance = 5`: whatever was meant, it is not the removal of its settings
        here.problem = kEntryHasMistake;
      } else {
        const config::Value* value = section->Find(path.back());
        if (!value) continue;
        const config::SettingSpec* spec = config::FindSetting(path.front(), path.back());
        if (IsPlain(*value)) here.value = config::CanonicalJson(*value).value_or(std::string());
        if (here.value.empty() || !spec || !config::FileToPref(*spec, *value)) here.problem = kEntryHasMistake;
      }
      listing.here[FormatEntryKey({EntryKind::kSetting, id})] = std::move(here);
    }
    const config::SettingsResolved resolved = config::ResolveSettings(parsed.value);
    listing.warnings = resolved.warnings.size() + resolved.more_warnings;
    return listing;
  }

  bool Takes(const EntryKey& key, const std::string& value) const override {
    if (!Owns(key)) return false;
    const config::Path path = SettingPathOf(key.id);
    const config::SettingSpec* spec = config::FindSetting(path.front(), path.back());
    const std::optional<config::Value> plain = PlainValue(value);
    return spec && plain && config::FileToPref(*spec, *plain).has_value();
  }

  std::optional<std::string> Edit(const std::string& text, const EntryKey& key, const std::optional<std::string>& value) const override {
    if (!Owns(key)) return std::nullopt;
    const config::Path path = SettingPathOf(key.id);
    config::EditResult edited;
    if (value) {
      const std::optional<config::Value> plain = PlainValue(*value);
      if (!plain) return std::nullopt;
      edited = config::SetValue(text, path, *plain);
    } else {
      edited = config::RemoveValue(text, path, /*keep_comment=*/true);
    }
    if (edited.status != config::EditStatus::kOk || edited.rewrote_table) return std::nullopt;
    return std::move(edited.text);
  }
};

}  // namespace

EntryListing::EntryListing() = default;
EntryListing::EntryListing(const EntryListing&) = default;
EntryListing::EntryListing(EntryListing&&) noexcept = default;
EntryListing& EntryListing::operator=(const EntryListing&) = default;
EntryListing& EntryListing::operator=(EntryListing&&) noexcept = default;
EntryListing::~EntryListing() = default;

EntryAdapter::EntryAdapter() = default;
EntryAdapter::~EntryAdapter() = default;
std::string EntryAdapter::NewText() const { return config::NewFileHeader(FileName()); }
std::string EntryAdapter::WhyNot(const std::string&, const EntryKey&, const std::optional<std::string>&) const { return kEntryNotEditable; }

std::unique_ptr<EntryAdapter> MakeSettingsAdapter() { return std::make_unique<SettingsAdapter>(); }

void RefuseUnusableRecords(const EntryAdapter& adapter, std::map<std::string, EntryRecord>* records) {
  for (auto& [key, record] : *records) {
    if (record.kind != EntryRecord::Kind::kLive) continue;
    const std::optional<EntryKey> parsed = ParseEntryKey(key);
    if (parsed && adapter.Takes(*parsed, record.value)) continue;
    record.kind = EntryRecord::Kind::kUnsupported;
    record.refused = true;
    record.version.clear();
    record.value.clear();
  }
}

}  // namespace crescent::sync
