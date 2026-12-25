// Copyright 2026 Crescent Authors. MIT License.
// Entry sync of the files whose entries are tables (docs/plans/v0.2/entry-sync.md, sections 4 and 5.2): rules.toml, one `cfg.rule.<id>` for each [rule.<id>]; layout.toml, one
// `cfg.panel.<id>` for each [panel.<id>] and one `cfg.widget.<id>` for each [widget.<id>]; and menus.toml, one
// `cfg.menu.<path>` for each node. A node's value is its own fields alone; a table inside it is a node of its own. A table that is only the way to others ([menu.work] never written, with
// [menu.work.ci] below it) is no entry. A name that is no id is no entry either, and neither edit touches it.
//
// What holds an entry back is found by the files' own readers, with the commands this computer has: a mistake, a command that is not here, a group that is missing, the limit of the file, a
// command that can start a program (program_check.h) and a text that looks like a secret (secret_scan.h). A record is refused for good only for what no commands.jsonc could mend
// (EntryAdapter::Takes); the rest is found by the trial of the new text (entry_files.h) and holds the change on this computer until it is mended.
//
// A panel's `open_at_start` stays on each computer: no value has it, a record that has it is refused (EntryMayTravel), and an edit leaves the one of this file as it is. A widget with `exec`
// is held on the computer it is on.
//
// Pure; also in the Windows build, where nothing arrives.
#pragma once

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/links_map.h"
#include "native/core/config/toml.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/entry_adapter.h"
#include "native/core/sync/entry_sync.h"

namespace crescent::sync {

// rules.toml. `normalizer`: the browser's rule for a site and an address, as ResolveRules takes it.
std::unique_ptr<EntryAdapter> MakeRulesAdapter(config::PatternNormalizer normalizer);

// The commands of this computer at this moment, as menus.toml is read with them.
struct EntryCommands {
  EntryCommands();
  EntryCommands(const EntryCommands&);
  EntryCommands(EntryCommands&&) noexcept;
  EntryCommands& operator=(const EntryCommands&);
  EntryCommands& operator=(EntryCommands&&) noexcept;
  ~EntryCommands();

  std::vector<config::CommandEntry> entries;
  config::CommandKeyIds ids;  // as ResolveMenus takes them
  std::string files;          // EntryCommandFiles, taken before they were read
};
// menus.toml. An adapter is for one look: make another when commands.jsonc may have changed.
std::unique_ptr<EntryAdapter> MakeMenusAdapter(EntryCommands commands);
// layout.toml. Which commands there are says only which widgets that stay here count for the limits of the file.
std::unique_ptr<EntryAdapter> MakeLayoutAdapter(EntryCommands commands);

// The ids of the nodes of menus.toml that came from another computer and are as they came (EntryArrived). `notes`: null when they cannot be read or are not the last ones, and then every node counts.
// `shared` and `local`: the two files as they are in use. A node that
// local/menus.toml writes itself is this computer's own.
std::set<std::string> ArrivedMenuNodes(const Crypto& crypto, const EntryNotes* notes, const config::Value& shared, const config::Value& local);

// For an adapter: the table a record or a step holds (canonical JSON), its fields in the order of the manual; none for anything else. And whether a text in it looks like a secret.
std::optional<config::Value> EntryTable(const std::string& canonical);
bool EntryHoldsSecret(const config::Value& value);

// What a person knows the entry by: a rule and a panel by the id, a menu node, a widget and a mode by the title and the id, a setting by its name. `value`: canonical JSON, or empty.
std::string EntryName(const std::string& key, const std::string& value);

}  // namespace crescent::sync
