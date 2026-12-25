// Copyright 2026 Crescent Authors. MIT License.
// Entry sync (docs/plans/v0.2/entry-sync.md, section 4): what one kind of entry adds. An adapter knows one config file: which entries its text holds, which values its reader takes, and
// how one entry is changed without touching the rest. No file I/O: entry_files.h reads and writes with it.
#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

#include "native/core/sync/entry_sync.h"

namespace crescent::sync {

struct EntryListing {
  EntryListing();
  EntryListing(const EntryListing&);
  EntryListing(EntryListing&&) noexcept;
  EntryListing& operator=(const EntryListing&);
  EntryListing& operator=(EntryListing&&) noexcept;
  ~EntryListing();

  std::map<std::string, EntryHere> here;  // by row key: every entry of the kinds that sync, also one its reader refuses
  size_t warnings = 0;                    // everything the reader says about the file, also about what does not sync
  std::set<EntryKind> unread;             // kinds of which nothing can be said, because their section is no table: one that is missing in `here` is not gone
  bool commands_known = true;             // false: kEntryUnknownCommand says only that the commands cannot be read now, and such an entry is not taken out
};

class EntryAdapter {
 public:
  EntryAdapter();
  EntryAdapter(const EntryAdapter&) = delete;
  EntryAdapter& operator=(const EntryAdapter&) = delete;
  virtual ~EntryAdapter();

  virtual std::string FileName() const = 0;  // "settings.toml"; below the config folder, "modes/focus.toml"
  virtual std::string NewText() const;       // what a file of this name begins with when sync makes it
  virtual bool Owns(const EntryKey& key) const = 0;
  // None when the text does not parse, or is larger than the browser reads (config::kMaxUserFileBytes). An empty text parses, and holds nothing.
  virtual std::optional<EntryListing> List(const std::string& text) const = 0;
  // Whether the file's reader takes this value (canonical JSON) without a warning.
  virtual bool Takes(const EntryKey& key, const std::string& value) const = 0;
  // The text with the entry set to `value`, or taken out (none). No byte that is not the entry's changes; none when that cannot be done.
  virtual std::optional<std::string> Edit(const std::string& text, const EntryKey& key, const std::optional<std::string>& value) const = 0;
  // Why Edit gave none, as an EntryStep::reason: kEntryNotEditable, unless the adapter knows better.
  virtual std::string WhyNot(const std::string& text, const EntryKey& key, const std::optional<std::string>& value) const;
};

// settings.toml, with the settings of SyncedSettings() and no others.
std::unique_ptr<EntryAdapter> MakeSettingsAdapter();

// Marks the live records `adapter` could not use as EntryRecord::kUnsupported: nothing is taken from them, and nothing is sent over them.
void RefuseUnusableRecords(const EntryAdapter& adapter, std::map<std::string, EntryRecord>* records);

}  // namespace crescent::sync
